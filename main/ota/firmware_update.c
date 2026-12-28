#include "firmware_update.h"

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_delta_ota.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#define LATEST_RELEASE_URL "https://api.github.com/repos/rts-component/rts_link/releases/latest"
#define RELEASE_ASSET_PREFIX "https://github.com/rts-component/rts_link/releases/download/"
#define RELEASE_ASSET_NAME "rts-link.upgrade"
#define DELTA_ASSET_FORMAT "rts-link-delta-from-v%s.patch"
#define DELTA_ASSET_NAME_MAX 96
#define RELEASE_RESPONSE_CAPACITY (16 * 1024)
#define OTA_BUFFER_SIZE (32 * 1024)
#define DELTA_PATCH_HEADER_SIZE 64
#define DELTA_PATCH_MAGIC 0xfccdde10u
#define DELTA_SHA256_SIZE 32
#define DELTA_HTTP_MAX_REDIRECTS 5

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

typedef struct {
    const esp_partition_t *source_partition;
    esp_ota_handle_t ota_handle;
    bool ota_started;
} delta_ota_context_t;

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

static const char *normalized_version(const char *version)
{
    return version != NULL && version[0] == 'v' ? version + 1 : version;
}

static void build_delta_asset_name(char *buffer, size_t buffer_size)
{
    buffer[0] = '\0';
    const esp_app_desc_t *app = esp_app_get_description();
    if (app == NULL || app->version[0] == '\0') {
        return;
    }
    snprintf(buffer, buffer_size, DELTA_ASSET_FORMAT,
             normalized_version(app->version));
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

    char delta_asset_name[DELTA_ASSET_NAME_MAX];
    build_delta_asset_name(delta_asset_name, sizeof(delta_asset_name));

    bool valid = copy_json_string(release->version, sizeof(release->version),
                                  cJSON_GetObjectItemCaseSensitive(root, "tag_name"));
    bool found_full_asset = false;
    cJSON *assets = cJSON_GetObjectItemCaseSensitive(root, "assets");
    if (valid && cJSON_IsArray(assets)) {
        cJSON *asset = NULL;
        cJSON_ArrayForEach(asset, assets) {
            cJSON *name = cJSON_GetObjectItemCaseSensitive(asset, "name");
            cJSON *url = cJSON_GetObjectItemCaseSensitive(asset, "browser_download_url");
            if (!cJSON_IsString(name) || name->valuestring == NULL ||
                !cJSON_IsString(url) || url->valuestring == NULL) {
                continue;
            }

            if (strcmp(name->valuestring, RELEASE_ASSET_NAME) == 0 &&
                !found_full_asset) {
                if (copy_json_string(release->download_url,
                                     sizeof(release->download_url), url) &&
                    is_expected_asset_url(release->download_url)) {
                    found_full_asset = true;
                } else {
                    memset(release->download_url, 0,
                           sizeof(release->download_url));
                }
            } else if (delta_asset_name[0] != '\0' &&
                       strcmp(name->valuestring, delta_asset_name) == 0 &&
                       release->delta_url[0] == '\0') {
                if (!copy_json_string(release->delta_url,
                                      sizeof(release->delta_url), url) ||
                    !is_expected_asset_url(release->delta_url)) {
                    memset(release->delta_url, 0, sizeof(release->delta_url));
                }
            }
        }
    }
    cJSON_Delete(root);

    if (!valid || !found_full_asset) {
        memset(release, 0, sizeof(*release));
        ESP_LOGE(TAG, "latest release is missing a valid %s asset",
                 RELEASE_ASSET_NAME);
        return ESP_ERR_INVALID_RESPONSE;
    }

    if (release->delta_url[0] != '\0') {
        ESP_LOGI(TAG, "latest release provides delta patch %s", delta_asset_name);
    }
    return ESP_OK;
}

static esp_err_t firmware_update_install_full(
    const firmware_release_t *release,
    firmware_update_progress_cb_t progress_cb,
    void *context)
{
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

static esp_err_t delta_read_cb(uint8_t *buf, size_t size, int src_offset,
                               void *user_data)
{
    delta_ota_context_t *context = user_data;
    if (context == NULL || context->source_partition == NULL || buf == NULL ||
        size == 0 || src_offset < 0) {
        return ESP_ERR_INVALID_ARG;
    }

    const size_t offset = (size_t)src_offset;
    if (offset > context->source_partition->size ||
        size > context->source_partition->size - offset) {
        return ESP_ERR_INVALID_SIZE;
    }
    return esp_partition_read(context->source_partition, offset, buf, size);
}

static esp_err_t delta_write_cb(const uint8_t *buf, size_t size,
                                void *user_data)
{
    delta_ota_context_t *context = user_data;
    if (context == NULL || !context->ota_started || buf == NULL || size == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    return esp_ota_write(context->ota_handle, buf, size);
}

static esp_err_t delta_open_http_stream(esp_http_client_handle_t client,
                                        int64_t *content_length)
{
    if (client == NULL || content_length == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    for (int redirect = 0; redirect <= DELTA_HTTP_MAX_REDIRECTS; redirect++) {
        esp_err_t err = esp_http_client_open(client, 0);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "cannot open delta patch download: %s",
                     esp_err_to_name(err));
            return err;
        }

        int64_t length = esp_http_client_fetch_headers(client);
        if (length < 0) {
            ESP_LOGE(TAG, "cannot read delta patch response headers");
            esp_http_client_close(client);
            return ESP_FAIL;
        }

        const int status = esp_http_client_get_status_code(client);
        if (status == 200) {
            *content_length = esp_http_client_is_chunked_response(client)
                                  ? -1
                                  : length;
            return ESP_OK;
        }

        const bool is_redirect = status == 301 || status == 302 ||
                                 status == 303 || status == 307 ||
                                 status == 308;
        esp_http_client_close(client);
        esp_http_client_clear_response_buffer(client);
        if (!is_redirect) {
            ESP_LOGE(TAG, "delta patch download returned HTTP %d", status);
            return ESP_FAIL;
        }
        if (redirect == DELTA_HTTP_MAX_REDIRECTS) {
            ESP_LOGE(TAG, "too many redirects downloading delta patch");
            return ESP_ERR_HTTP_MAX_REDIRECT;
        }
        err = esp_http_client_set_redirection(client);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "cannot follow delta patch redirect: %s",
                     esp_err_to_name(err));
            return err;
        }
    }

    return ESP_ERR_HTTP_MAX_REDIRECT;
}

static esp_err_t delta_read_exact(esp_http_client_handle_t client,
                                  uint8_t *buffer, size_t length)
{
    size_t offset = 0;
    while (offset < length) {
        int read = esp_http_client_read(client, (char *)buffer + offset,
                                        (int)(length - offset));
        if (read < 0) {
            return ESP_FAIL;
        }
        if (read == 0) {
            return ESP_ERR_INVALID_SIZE;
        }
        offset += (size_t)read;
    }
    return ESP_OK;
}

static void format_sha256_hex(char output[DELTA_SHA256_SIZE * 2 + 1],
                              const uint8_t *sha256)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < DELTA_SHA256_SIZE; i++) {
        output[i * 2] = digits[sha256[i] >> 4];
        output[i * 2 + 1] = digits[sha256[i] & 0x0f];
    }
    output[DELTA_SHA256_SIZE * 2] = '\0';
}

static esp_err_t verify_delta_patch_header(const uint8_t *header,
                                           const uint8_t *running_sha)
{
    uint32_t magic = 0;
    memcpy(&magic, header, sizeof(magic));
    if (magic != DELTA_PATCH_MAGIC) {
        ESP_LOGE(TAG, "invalid delta patch magic");
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (memcmp(header + sizeof(magic), running_sha, DELTA_SHA256_SIZE) != 0) {
        char patch_sha_hex[DELTA_SHA256_SIZE * 2 + 1];
        char running_sha_hex[DELTA_SHA256_SIZE * 2 + 1];
        format_sha256_hex(patch_sha_hex, header + sizeof(magic));
        format_sha256_hex(running_sha_hex, running_sha);
        ESP_LOGE(TAG,
                 "delta patch base digest does not match running firmware "
                 "(patch=%s, running=%s)",
                 patch_sha_hex, running_sha_hex);
        return ESP_ERR_INVALID_VERSION;
    }
    return ESP_OK;
}

static esp_err_t firmware_update_install_delta(
    const firmware_release_t *release,
    firmware_update_progress_cb_t progress_cb,
    void *context)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *destination =
        esp_ota_get_next_update_partition(NULL);
    if (running == NULL || destination == NULL || running == destination) {
        ESP_LOGE(TAG, "delta OTA requires two OTA app partitions");
        return ESP_ERR_NOT_FOUND;
    }
    if (running->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MAX ||
        destination->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MAX) {
        ESP_LOGE(TAG, "delta OTA partitions are not OTA app partitions");
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t running_sha[DELTA_SHA256_SIZE] = {0};
    esp_err_t err = esp_partition_get_sha256(running, running_sha);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot hash running firmware partition: %s",
                 esp_err_to_name(err));
        return err;
    }

    uint8_t *read_buffer = heap_caps_malloc(
        OTA_BUFFER_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (read_buffer == NULL) {
        read_buffer = malloc(OTA_BUFFER_SIZE);
    }
    if (read_buffer == NULL) {
        return ESP_ERR_NO_MEM;
    }

    log_wifi_link_info();
    const int64_t delta_start_us = esp_timer_get_time();
    size_t downloaded = 0;
    esp_http_client_handle_t client = NULL;
    esp_delta_ota_handle_t delta = NULL;
    esp_ota_handle_t ota_handle = 0;
    bool ota_started = false;
    int64_t content_length = 0;

    const esp_http_client_config_t http_config = {
        .url = release->delta_url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 30000,
        .buffer_size = OTA_BUFFER_SIZE,
        .buffer_size_tx = 4096,
    };
    client = esp_http_client_init(&http_config);
    if (client == NULL) {
        ESP_LOGE(TAG, "cannot create HTTP client for delta OTA");
        err = ESP_FAIL;
        goto cleanup_buffer;
    }

    err = delta_open_http_stream(client, &content_length);
    if (err != ESP_OK) {
        goto cleanup_client;
    }
    if (content_length == 0 ||
        (content_length > 0 && content_length <= DELTA_PATCH_HEADER_SIZE)) {
        ESP_LOGE(TAG, "delta patch has an invalid size");
        err = ESP_ERR_INVALID_SIZE;
        goto cleanup_client;
    }

    uint8_t header[DELTA_PATCH_HEADER_SIZE];
    err = delta_read_exact(client, header, sizeof(header));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot read delta patch header: %s",
                 esp_err_to_name(err));
        goto cleanup_client;
    }
    err = verify_delta_patch_header(header, running_sha);
    if (err != ESP_OK) {
        goto cleanup_client;
    }
    downloaded = sizeof(header);

    err = esp_ota_begin(destination, OTA_SIZE_UNKNOWN, &ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot start delta OTA on %s: %s",
                 destination->label, esp_err_to_name(err));
        goto cleanup_client;
    }
    ota_started = true;

    delta_ota_context_t delta_context = {
        .source_partition = running,
        .ota_handle = ota_handle,
        .ota_started = true,
    };
    esp_delta_ota_cfg_t delta_config = {
        .user_data = &delta_context,
        .read_cb_with_user_data = delta_read_cb,
        .write_cb_with_user_data = delta_write_cb,
    };
    delta = esp_delta_ota_init(&delta_config);
    if (delta == NULL) {
        ESP_LOGE(TAG, "cannot initialize delta OTA engine");
        err = ESP_FAIL;
        goto cleanup_ota;
    }

    const int progress_total =
        content_length > 0 && content_length <= INT_MAX
            ? (int)content_length
            : 0;
    while (err == ESP_OK) {
        int read = esp_http_client_read(client, (char *)read_buffer,
                                        OTA_BUFFER_SIZE);
        if (read < 0) {
            ESP_LOGE(TAG, "error reading delta patch");
            err = ESP_FAIL;
            break;
        }
        if (read == 0) {
            if (!esp_http_client_is_complete_data_received(client)) {
                ESP_LOGE(TAG, "delta patch download ended before all bytes arrived");
                err = ESP_ERR_INVALID_SIZE;
            }
            break;
        }

        err = esp_delta_ota_feed_patch(delta, read_buffer, read);
        if (err != ESP_OK) {
            break;
        }
        downloaded += (size_t)read;
        if (progress_cb != NULL) {
            progress_cb((int)downloaded, progress_total, context);
        }
    }

    if (err == ESP_OK && content_length > 0 &&
        downloaded != (size_t)content_length) {
        ESP_LOGE(TAG, "delta patch size mismatch: got %u, expected %lld",
                 (unsigned)downloaded, (long long)content_length);
        err = ESP_ERR_INVALID_SIZE;
    }
    if (err == ESP_OK && !esp_http_client_is_complete_data_received(client)) {
        ESP_LOGE(TAG, "delta patch download is incomplete");
        err = ESP_ERR_OTA_VALIDATE_FAILED;
    }
    if (err == ESP_OK) {
        err = esp_delta_ota_finalize(delta);
    }
    esp_err_t deinit_err = esp_delta_ota_deinit(delta);
    delta = NULL;
    if (err == ESP_OK && deinit_err != ESP_OK) {
        err = deinit_err;
    }
    if (err != ESP_OK) {
        goto cleanup_ota;
    }

    err = esp_ota_end(ota_handle);
    ota_started = false;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "delta OTA image validation failed: %s",
                 esp_err_to_name(err));
        goto cleanup_client;
    }

    esp_app_desc_t image_description = {0};
    err = esp_ota_get_partition_description(destination, &image_description);
    if (err == ESP_OK &&
        (strcmp(image_description.project_name, "rts_link") != 0 ||
         strcmp(normalized_version(image_description.version),
                normalized_version(release->version)) != 0)) {
        ESP_LOGE(TAG, "delta OTA image identity does not match release tag");
        err = ESP_ERR_INVALID_VERSION;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot validate delta OTA image description: %s",
                 esp_err_to_name(err));
        goto cleanup_client;
    }

    err = esp_ota_set_boot_partition(destination);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot select delta OTA boot partition: %s",
                 esp_err_to_name(err));
        goto cleanup_client;
    }

cleanup_ota:
    if (delta != NULL) {
        esp_delta_ota_deinit(delta);
        delta = NULL;
    }
    if (ota_started) {
        esp_err_t abort_err = esp_ota_abort(ota_handle);
        ota_started = false;
        if (abort_err != ESP_OK) {
            ESP_LOGE(TAG, "delta OTA cleanup failed: %s",
                     esp_err_to_name(abort_err));
        }
    }

cleanup_client:
    esp_http_client_close(client);
    esp_http_client_cleanup(client);

cleanup_buffer:
    free(read_buffer);
    ESP_LOGI(TAG,
             "Delta OTA summary: patch_bytes=%u, total=%lld ms, result=%s",
             (unsigned)downloaded,
             (long long)((esp_timer_get_time() - delta_start_us) / 1000),
             esp_err_to_name(err));
    return err;
}

esp_err_t firmware_update_install(const firmware_release_t *release,
                                  firmware_update_progress_cb_t progress_cb,
                                  void *context)
{
    if (release == NULL || release->version[0] == '\0' ||
        !is_expected_asset_url(release->download_url)) {
        return ESP_ERR_INVALID_ARG;
    }

    if (release->delta_url[0] != '\0' &&
        is_expected_asset_url(release->delta_url)) {
        ESP_LOGI(TAG, "trying delta OTA with %s", release->delta_url);
        esp_err_t delta_err =
            firmware_update_install_delta(release, progress_cb, context);
        if (delta_err == ESP_OK) {
            return ESP_OK;
        }
        ESP_LOGW(TAG, "delta OTA failed (%s); falling back to full image",
                 esp_err_to_name(delta_err));
    }

    return firmware_update_install_full(release, progress_cb, context);
}
