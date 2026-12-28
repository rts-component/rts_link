#include "firmware_update.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#define LATEST_RELEASE_URL "https://api.github.com/repos/rts-component/rts_link/releases/latest"
#define RELEASE_ASSET_PREFIX "https://github.com/rts-component/rts_link/releases/download/"
#define RELEASE_ASSET_NAME "rts-link.upgrade"
#define RELEASE_RESPONSE_CAPACITY (16 * 1024)
#define OTA_BUFFER_SIZE (32 * 1024)

static const char *TAG = "firmware_update";

typedef struct {
    char *data;
    size_t capacity;
    size_t length;
} response_buffer_t;

typedef struct {
    bool perform_active;
    int64_t last_data_time_us;
    size_t bytes_in_perform;
    size_t total_bytes;
    int64_t receive_phase_us;
    int64_t post_receive_phase_us;
    int64_t no_data_phase_us;
    unsigned perform_count;
} ota_diagnostics_t;

static esp_err_t ota_http_event_handler(esp_http_client_event_t *event)
{
    ota_diagnostics_t *diagnostics = event->user_data;
    if (event->event_id == HTTP_EVENT_ON_DATA && diagnostics != NULL &&
        diagnostics->perform_active && event->data_len > 0) {
        diagnostics->last_data_time_us = esp_timer_get_time();
        diagnostics->bytes_in_perform += (size_t)event->data_len;
    }

    return ESP_OK;
}

static const char *wifi_power_save_mode_name(wifi_ps_type_t mode)
{
    switch (mode) {
    case WIFI_PS_NONE:
        return "none";
    case WIFI_PS_MIN_MODEM:
        return "min-modem";
    case WIFI_PS_MAX_MODEM:
        return "max-modem";
    default:
        return "unknown";
    }
}

static void log_wifi_link_info(void)
{
    wifi_ap_record_t ap_info = {0};
    esp_err_t err = esp_wifi_sta_get_ap_info(&ap_info);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "cannot read Wi-Fi AP info: %s", esp_err_to_name(err));
        return;
    }

    wifi_ps_type_t power_save_mode;
    err = esp_wifi_get_ps(&power_save_mode);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "cannot read Wi-Fi power-save mode: %s", esp_err_to_name(err));
        return;
    }

    ESP_LOGI(TAG, "Wi-Fi link: RSSI=%d dBm, channel=%u, power-save=%s",
             (int)ap_info.rssi, (unsigned)ap_info.primary,
             wifi_power_save_mode_name(power_save_mode));
}

static esp_err_t release_http_event_handler(esp_http_client_event_t *event)
{
    if (event->event_id != HTTP_EVENT_ON_DATA) {
        return ESP_OK;
    }

    response_buffer_t *response = event->user_data;
    if (response == NULL || response->data == NULL || event->data_len < 0) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t length = (size_t)event->data_len;
    if (length > response->capacity - response->length - 1) {
        ESP_LOGE(TAG, "latest-release response exceeded %u bytes",
                 (unsigned)response->capacity);
        return ESP_ERR_NO_MEM;
    }

    memcpy(response->data + response->length, event->data, length);
    response->length += length;
    response->data[response->length] = '\0';
    return ESP_OK;
}

static bool is_expected_asset_url(const char *url)
{
    const size_t prefix_length = sizeof(RELEASE_ASSET_PREFIX) - 1;
    return url != NULL && strncmp(url, RELEASE_ASSET_PREFIX, prefix_length) == 0;
}

static bool copy_json_string(char *destination, size_t destination_size,
                             const cJSON *item)
{
    if (!cJSON_IsString(item) || item->valuestring == NULL) {
        return false;
    }

    size_t length = strlen(item->valuestring);
    if (length >= destination_size) {
        return false;
    }
    memcpy(destination, item->valuestring, length + 1);
    return true;
}

esp_err_t firmware_update_fetch_latest(firmware_release_t *release)
{
    if (release == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(release, 0, sizeof(*release));

    response_buffer_t response = {
        .data = calloc(1, RELEASE_RESPONSE_CAPACITY),
        .capacity = RELEASE_RESPONSE_CAPACITY,
    };
    if (response.data == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const esp_http_client_config_t config = {
        .url = LATEST_RELEASE_URL,
        .event_handler = release_http_event_handler,
        .user_data = &response,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 20000,
        .buffer_size = 4096,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        ESP_LOGE(TAG, "cannot create HTTP client for release query");
        free(response.data);
        return ESP_FAIL;
    }

    esp_err_t err = esp_http_client_set_header(client, "Accept", "application/vnd.github+json");
    if (err == ESP_OK) {
        err = esp_http_client_set_header(client, "User-Agent", "rts-link-firmware-updater");
    }
    if (err == ESP_OK) {
        err = esp_http_client_perform(client);
    }
    int status_code = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "release query failed: %s", esp_err_to_name(err));
        free(response.data);
        return err;
    }
    if (status_code != 200) {
        ESP_LOGE(TAG, "release query returned HTTP %d", status_code);
        free(response.data);
        return ESP_FAIL;
    }

    cJSON *root = cJSON_ParseWithLength(response.data, response.length);
    free(response.data);
    if (root == NULL) {
        ESP_LOGE(TAG, "cannot parse latest-release response");
        return ESP_ERR_INVALID_RESPONSE;
    }

    bool found_asset = false;
    bool valid = copy_json_string(release->version, sizeof(release->version),
                                  cJSON_GetObjectItemCaseSensitive(root, "tag_name"));
    cJSON *assets = cJSON_GetObjectItemCaseSensitive(root, "assets");
    if (valid && cJSON_IsArray(assets)) {
        cJSON *asset = NULL;
        cJSON_ArrayForEach(asset, assets) {
            cJSON *name = cJSON_GetObjectItemCaseSensitive(asset, "name");
            if (!cJSON_IsString(name) || name->valuestring == NULL ||
                strcmp(name->valuestring, RELEASE_ASSET_NAME) != 0) {
                continue;
            }

            cJSON *url = cJSON_GetObjectItemCaseSensitive(asset, "browser_download_url");
            valid = copy_json_string(release->download_url, sizeof(release->download_url), url) &&
                    is_expected_asset_url(release->download_url);
            found_asset = valid;
            break;
        }
    }
    cJSON_Delete(root);

    if (!valid || !found_asset) {
        memset(release, 0, sizeof(*release));
        ESP_LOGE(TAG, "latest release is missing a valid %s asset", RELEASE_ASSET_NAME);
        return ESP_ERR_INVALID_RESPONSE;
    }

    return ESP_OK;
}

static const char *normalized_version(const char *version)
{
    return version != NULL && version[0] == 'v' ? version + 1 : version;
}

esp_err_t firmware_update_install(const firmware_release_t *release,
                                  firmware_update_progress_cb_t progress_cb,
                                  void *context)
{
    if (release == NULL || release->version[0] == '\0' ||
        !is_expected_asset_url(release->download_url)) {
        return ESP_ERR_INVALID_ARG;
    }

    ota_diagnostics_t diagnostics = {0};
    const esp_http_client_config_t http_config = {
        .url = release->download_url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 30000,
        .buffer_size = OTA_BUFFER_SIZE,
        .buffer_size_tx = 4096,
        .event_handler = ota_http_event_handler,
        .user_data = &diagnostics,
    };
    const esp_https_ota_config_t ota_config = {
        .http_config = &http_config,
        .buffer_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
    };

    const int64_t ota_start_us = esp_timer_get_time();
    int64_t transfer_setup_us = 0;
    log_wifi_link_info();
    esp_https_ota_handle_t ota_handle = NULL;
    esp_err_t err = esp_https_ota_begin(&ota_config, &ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot start OTA: %s", esp_err_to_name(err));
        ESP_LOGI(TAG, "OTA timing: begin failed after %lld ms",
                 (long long)((esp_timer_get_time() - ota_start_us) / 1000));
        return err;
    }

    esp_app_desc_t image_description = {0};
    err = esp_https_ota_get_img_desc(ota_handle, &image_description);
    if (err == ESP_OK &&
        (strcmp(image_description.project_name, "rts_link") != 0 ||
         strcmp(normalized_version(image_description.version),
                normalized_version(release->version)) != 0)) {
        ESP_LOGE(TAG, "downloaded image identity does not match release tag");
        err = ESP_ERR_INVALID_VERSION;
    }

    while (err == ESP_OK || err == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        const int64_t perform_start_us = esp_timer_get_time();
        if (diagnostics.perform_count == 0) {
            transfer_setup_us = perform_start_us - ota_start_us;
        }
        diagnostics.perform_active = true;
        diagnostics.last_data_time_us = 0;
        diagnostics.bytes_in_perform = 0;
        err = esp_https_ota_perform(ota_handle);
        const int64_t perform_end_us = esp_timer_get_time();
        diagnostics.perform_active = false;
        diagnostics.perform_count++;

        const int64_t perform_time_us = perform_end_us - perform_start_us;
        if (diagnostics.bytes_in_perform > 0 &&
            diagnostics.last_data_time_us >= perform_start_us &&
            diagnostics.last_data_time_us <= perform_end_us) {
            const int64_t receive_phase_us =
                diagnostics.last_data_time_us - perform_start_us;
            const int64_t post_receive_phase_us =
                perform_end_us - diagnostics.last_data_time_us;
            diagnostics.total_bytes += diagnostics.bytes_in_perform;
            diagnostics.receive_phase_us += receive_phase_us;
            diagnostics.post_receive_phase_us += post_receive_phase_us;
            ESP_LOGI(TAG,
                     "OTA timing chunk: bytes=%u, receive-phase=%lld ms, "
                     "post-receive=%lld ms, perform=%lld ms",
                     (unsigned)diagnostics.bytes_in_perform,
                     (long long)(receive_phase_us / 1000),
                     (long long)(post_receive_phase_us / 1000),
                     (long long)(perform_time_us / 1000));
        } else {
            diagnostics.no_data_phase_us += perform_time_us;
            ESP_LOGI(TAG, "OTA timing chunk: no data, perform=%lld ms",
                     (long long)(perform_time_us / 1000));
        }

        if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS && err != ESP_OK) {
            break;
        }

        if (progress_cb != NULL) {
            progress_cb(esp_https_ota_get_image_len_read(ota_handle),
                        esp_https_ota_get_image_size(ota_handle), context);
        }
        if (err == ESP_OK) {
            break;
        }
    }

    if (err == ESP_OK && !esp_https_ota_is_complete_data_received(ota_handle)) {
        ESP_LOGE(TAG, "OTA image download ended before all bytes arrived");
        err = ESP_ERR_OTA_VALIDATE_FAILED;
    }

    const int64_t finalize_start_us = esp_timer_get_time();
    if (err == ESP_OK) {
        err = esp_https_ota_finish(ota_handle);
        ota_handle = NULL;
    } else {
        esp_err_t abort_err = esp_https_ota_abort(ota_handle);
        ota_handle = NULL;
        if (abort_err != ESP_OK) {
            ESP_LOGE(TAG, "OTA cleanup failed: %s", esp_err_to_name(abort_err));
        }
    }

    const int64_t finalize_time_us = esp_timer_get_time() - finalize_start_us;
    const int64_t ota_elapsed_us = esp_timer_get_time() - ota_start_us;
    ESP_LOGI(TAG,
             "OTA timing summary: setup=%lld ms, received=%u bytes, "
             "receive-phase=%lld ms, post-receive=%lld ms, no-data=%lld ms, "
             "finalize=%lld ms, total=%lld ms",
             (long long)(transfer_setup_us / 1000),
             (unsigned)diagnostics.total_bytes,
             (long long)(diagnostics.receive_phase_us / 1000),
             (long long)(diagnostics.post_receive_phase_us / 1000),
             (long long)(diagnostics.no_data_phase_us / 1000),
             (long long)(finalize_time_us / 1000),
             (long long)(ota_elapsed_us / 1000));

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA failed: %s", esp_err_to_name(err));
    }
    return err;
}
