#include "actions.h"
#include "images.h"
#include "screens.h"
#include "eez-flow.h"
#include "vars.h"
#include "esp_http_client.h"
#include "esp_lvgl_port.h"
#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi_station.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "action_weather_view";

#define MAX_HTTP_OUTPUT_BUFFER 1024
#define WEATHER_URL \
    "http://api.seniverse.com/v3/weather/now.json?key=SthmC9_RGXZ7plg7Z&location=shenzhen&language=en&unit=c"

typedef struct
{
    char *data;
    size_t capacity;
    size_t length;
} http_response_t;

static volatile bool s_request_active = false;

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    switch(evt->event_id)
    {
    case HTTP_EVENT_ERROR:
        ESP_LOGD(TAG, "HTTP_EVENT_ERROR");
        break;
    case HTTP_EVENT_ON_CONNECTED:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_CONNECTED");
        break;
    case HTTP_EVENT_HEADER_SENT:
        ESP_LOGD(TAG, "HTTP_EVENT_HEADER_SENT");
        break;
    case HTTP_EVENT_ON_HEADER:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_HEADER, key=%s, value=%s", evt->header_key, evt->header_value);
        break;
    case HTTP_EVENT_ON_DATA:
    {
        ESP_LOGD(TAG, "HTTP_EVENT_ON_DATA, len=%d", evt->data_len);
        http_response_t *response = (http_response_t *)evt->user_data;
        if(!response || !response->data || response->capacity == 0) break;
        if(response->length >= response->capacity - 1) break;
        size_t available = response->capacity - 1 - response->length;
        size_t copy_len = (size_t)evt->data_len;
        if(copy_len > available) copy_len = available;
        memcpy(response->data + response->length, evt->data, copy_len);
        response->length += copy_len;
        response->data[response->length] = '\0';
        break;
    }
    case HTTP_EVENT_ON_FINISH:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_FINISH");
        break;
    case HTTP_EVENT_DISCONNECTED:
        ESP_LOGD(TAG, "HTTP_EVENT_DISCONNECTED");
        break;
    case HTTP_EVENT_REDIRECT:
        ESP_LOGD(TAG, "HTTP_EVENT_REDIRECT");
        esp_http_client_set_redirection(evt->client);
        break;
    default:
        break;
    }
    return ESP_OK;
}

static const lv_img_dsc_t *weather_img[] =
{
    &img_0_2x,
    &img_1_2x,
    &img_2_2x,
    &img_3_2x,
    &img_4_2x,
    &img_5_2x,
    &img_6_2x,
    &img_7_2x,
    &img_8_2x,
    &img_9_2x,
    &img_10_2x,
    &img_11_2x,
    &img_12_2x,
    &img_13_2x,
    &img_14_2x,
    &img_15_2x,
    &img_16_2x,
    &img_17_2x,
    &img_18_2x,
    &img_19_2x,
    &img_20_2x,
    &img_21_2x,
    &img_22_2x,
    &img_23_2x,
    &img_24_2x,
    &img_25_2x,
    &img_26_2x,
    &img_27_2x,
    &img_28_2x,
    &img_29_2x,
    &img_30_2x,
    &img_31_2x,
    &img_32_2x,
    &img_33_2x,
    &img_34_2x,
    &img_35_2x,
    &img_36_2x,
    &img_37_2x,
    &img_38_2x,
};

static void update_weather_ui(const char *city, const char *temperature,
                              const char *status, const char *code_str)
{
    lvgl_port_lock(0);
    if(objects.weather_view && objects.weather_city && objects.weather_temperature &&
       objects.weather_status && objects.weather_img)
    {
        lv_label_set_text(objects.weather_city, city);
        lv_label_set_text_fmt(objects.weather_temperature, "%s °C", temperature);
        lv_label_set_text(objects.weather_status, status);

        char *end = NULL;
        long code = strtol(code_str, &end, 10);
        if(end != code_str && code >= 0 &&
           code < (long)(sizeof(weather_img) / sizeof(weather_img[0])))
        {
            lv_image_set_src(objects.weather_img, weather_img[code]);
        }
        else
        {
            lv_image_set_src(objects.weather_img, &img_99_2x);
        }
    }
    lvgl_port_unlock();
}

static void weather_fetch_task(void *arg)
{
    (void)arg;
    char *response = (char *)calloc(1, MAX_HTTP_OUTPUT_BUFFER + 1);
    if(!response)
    {
        update_weather_ui("NA", "--", "Out of memory", "99");
        s_request_active = false;
        vTaskDelete(NULL);
        return;
    }

    http_response_t response_ctx = {
        .data = response,
        .capacity = MAX_HTTP_OUTPUT_BUFFER + 1,
        .length = 0,
    };

    const esp_http_client_config_t config = {
        .url = WEATHER_URL,
        .event_handler = http_event_handler,
        .user_data = &response_ctx,
        .timeout_ms = 8000,
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if(!client)
    {
        ESP_LOGE(TAG, "cannot create http client");
        update_weather_ui("NA", "--", "HTTP init failed", "99");
        free(response);
        s_request_active = false;
        vTaskDelete(NULL);
        return;
    }

    esp_err_t err = esp_http_client_perform(client);
    int status_code = esp_http_client_get_status_code(client);
    int64_t content_length = esp_http_client_get_content_length(client);
    if(err != ESP_OK || status_code != 200)
    {
        ESP_LOGE(TAG, "HTTP GET failed: %s, status=%d, length=%" PRId64,
                 esp_err_to_name(err), status_code, content_length);
        update_weather_ui("NA", "--", "Request failed", "99");
        esp_http_client_cleanup(client);
        free(response);
        s_request_active = false;
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "HTTP GET status=%d, length=%" PRId64, status_code, content_length);

    cJSON *root = cJSON_Parse(response);
    if(root == NULL)
    {
        ESP_LOGE(TAG, "invalid weather json: %s", cJSON_GetErrorPtr());
        update_weather_ui("NA", "--", "Invalid response", "99");
    }
    else
    {
        const char *city = "NA";
        const char *temperature = "--";
        const char *text = "Unknown";
        const char *code = "99";

        cJSON *results = cJSON_GetObjectItem(root, "results");
        cJSON *result = cJSON_IsArray(results) ? cJSON_GetArrayItem(results, 0) : NULL;
        if(result != NULL)
        {
            cJSON *location = cJSON_GetObjectItem(result, "location");
            cJSON *name = cJSON_GetObjectItem(location, "name");
            if(cJSON_IsString(name) && name->valuestring)
            {
                city = name->valuestring;
            }

            cJSON *now = cJSON_GetObjectItem(result, "now");
            cJSON *weather_text = cJSON_GetObjectItem(now, "text");
            cJSON *temp = cJSON_GetObjectItem(now, "temperature");
            cJSON *weather_code = cJSON_GetObjectItem(now, "code");

            if(cJSON_IsString(weather_text) && weather_text->valuestring)
            {
                text = weather_text->valuestring;
            }
            if(cJSON_IsString(temp) && temp->valuestring)
            {
                temperature = temp->valuestring;
            }
            if(cJSON_IsString(weather_code) && weather_code->valuestring)
            {
                code = weather_code->valuestring;
            }
            ESP_LOGI(TAG, "weather %s: %s %s°C (code %s)", city, text, temperature, code);
        }
        else
        {
            ESP_LOGW(TAG, "weather json has no results");
        }

        update_weather_ui(city, temperature, text, code);
        cJSON_Delete(root);
    }

    esp_http_client_cleanup(client);
    free(response);
    s_request_active = false;
    vTaskDelete(NULL);
}

void action_weather_view_loaded(lv_event_t *e)
{
    (void)e;
    if(!objects.weather_city || !objects.weather_temperature ||
       !objects.weather_status || !objects.weather_img)
    {
        return;
    }

    if(!wifi_station_is_connected())
    {
        ESP_LOGW(TAG, "wifi is not connected");
        lv_label_set_text(objects.weather_city, "NA");
        lv_label_set_text(objects.weather_temperature, "-- °C");
        lv_label_set_text(objects.weather_status, "No WiFi");
        lv_image_set_src(objects.weather_img, &img_99_2x);
        return;
    }

    if(s_request_active)
    {
        return;
    }

    lv_label_set_text(objects.weather_status, "Loading...");
    s_request_active = true;
    if(xTaskCreate(weather_fetch_task, "weather_fetch", 10 * 1024, NULL, 4, NULL) != pdPASS)
    {
        ESP_LOGE(TAG, "cannot create weather task");
        s_request_active = false;
        lv_label_set_text(objects.weather_status, "Task failed");
    }
}
