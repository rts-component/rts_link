#include "actions.h"
#include "images.h"
#include "screens.h"
#include "eez-flow.h"
#include "vars.h"
#include "images.h"
#include "esp_http_client.h"
#include "cJSON.h"
#include "esp_log.h"

static const char *TAG = "action_weather_view";

#define MAX_HTTP_OUTPUT_BUFFER 512

#define MIN(x, y)              (((x) < (y)) ? (x) : (y))

static esp_err_t _http_event_handler(esp_http_client_event_t *evt)
{
    static char *output_buffer; // Buffer to store response of http request from event handler
    static int output_len;      // Stores number of bytes read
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
        ESP_LOGD(TAG, "HTTP_EVENT_ON_DATA, len=%d", evt->data_len);
        // Clean the buffer in case of a new request
        if(output_len == 0 && evt->user_data)
        {
            // we are just starting to copy the output data into the use
            memset(evt->user_data, 0, MAX_HTTP_OUTPUT_BUFFER);
        }
        /*
         *  Check for chunked encoding is added as the URL for chunked encoding used in this example returns binary data.
         *  However, event handler can also be used in case chunked encoding is used.
         */
        if(!esp_http_client_is_chunked_response(evt->client))
        {
            // If user_data buffer is configured, copy the response into the buffer
            int copy_len = 0;
            if(evt->user_data)
            {
                // The last byte in evt->user_data is kept for the NULL character in case of out-of-bound access.
                copy_len = MIN(evt->data_len, (MAX_HTTP_OUTPUT_BUFFER - output_len));
                if(copy_len)
                {
                    memcpy(evt->user_data + output_len, evt->data, copy_len);
                }
            }
            else
            {
                int content_len = esp_http_client_get_content_length(evt->client);
                if(output_buffer == NULL)
                {
                    // We initialize output_buffer with 0 because it is used by strlen() and similar functions therefore should be null terminated.
                    output_buffer = (char *)calloc(content_len + 1, sizeof(char));
                    output_len = 0;
                    if(output_buffer == NULL)
                    {
                        ESP_LOGE(TAG, "Failed to allocate memory for output buffer");
                        return ESP_FAIL;
                    }
                }
                copy_len = MIN(evt->data_len, (content_len - output_len));
                if(copy_len)
                {
                    memcpy(output_buffer + output_len, evt->data, copy_len);
                }
            }
            output_len += copy_len;
        }

        break;
    case HTTP_EVENT_ON_FINISH:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_FINISH");
        if(output_buffer != NULL)
        {
#if CONFIG_EXAMPLE_ENABLE_RESPONSE_BUFFER_DUMP
            ESP_LOG_BUFFER_HEX(TAG, output_buffer, output_len);
#endif
            free(output_buffer);
            output_buffer = NULL;
        }
        output_len = 0;
        break;
    case HTTP_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "HTTP_EVENT_DISCONNECTED");
        int mbedtls_err = 0;
        // esp_err_t err = esp_tls_get_and_clear_last_error((esp_tls_error_handle_t)evt->data, &mbedtls_err, NULL);
        // if (err != 0) {
        //     ESP_LOGI(TAG, "Last esp error code: 0x%x", err);
        //     ESP_LOGI(TAG, "Last mbedtls failure: 0x%x", mbedtls_err);
        // }
        if(output_buffer != NULL)
        {
            free(output_buffer);
            output_buffer = NULL;
        }
        output_len = 0;
        break;
    case HTTP_EVENT_ON_HEADERS_COMPLETE:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_HEADERS_COMPLETE");
        break;
    case HTTP_EVENT_ON_STATUS_CODE:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_STATUS_CODE");
        break;
    case HTTP_EVENT_REDIRECT:
        ESP_LOGD(TAG, "HTTP_EVENT_REDIRECT");
        esp_http_client_set_header(evt->client, "From", "user@example.com");
        esp_http_client_set_header(evt->client, "Accept", "text/html");
        esp_http_client_set_redirection(evt->client);
        break;
    }
    return ESP_OK;
}

static void weather_request(void (*callback)(char *city_str, char *temp_str, char *status_str, char *code_str))
{
    // Declare local_response_buffer with size (MAX_HTTP_OUTPUT_BUFFER + 1) to prevent out of bound access when
    // it is used by functions like strlen(). The buffer should only be used upto size MAX_HTTP_OUTPUT_BUFFER
    char local_response_buffer[MAX_HTTP_OUTPUT_BUFFER + 1] = {0};
    /**
     * NOTE: All the configuration parameters for http_client must be specified either in URL or as host and path parameters.
     * If host and path parameters are not set, query parameter will be ignored. In such cases,
     * query parameter should be specified in URL.
     *
     * If URL as well as host and path parameters are specified, values of host and path will be considered.
     */
    esp_http_client_config_t config = {
        .url = "http://api.seniverse.com/v3/weather/now.json?key=SthmC9_RGXZ7plg7Z&location=shenzhen&language=en&unit=c",
        .path = "/get",
        .query = "esp",
        .event_handler = _http_event_handler,
        .user_data = local_response_buffer, // Pass address of local buffer to get response
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);

    // GET
    esp_err_t err = esp_http_client_perform(client);
    if(err == ESP_OK)
    {
        ESP_LOGI(TAG, "HTTP GET Status = %d, content_length = %" PRId64,
                 esp_http_client_get_status_code(client),
                 esp_http_client_get_content_length(client));
    }
    else
    {
        ESP_LOGE(TAG, "HTTP GET request failed: %s", esp_err_to_name(err));
    }

    ESP_LOG_BUFFER_CHAR(TAG, local_response_buffer, strlen(local_response_buffer));

    esp_http_client_cleanup(client);

    cJSON *root = cJSON_Parse(local_response_buffer);
    if(root == NULL)
    {
        ESP_LOGE(TAG, "Error before: [%s]\n", cJSON_GetErrorPtr());
    }
    else
    {
        // Get the "results" array
        cJSON *results = cJSON_GetObjectItem(root, "results");
        if(results != NULL && cJSON_IsArray(results))
        {
            // Get the first object in the "results" array
            cJSON *result = cJSON_GetArrayItem(results, 0);
            if(result != NULL)
            {
                // Parse "location" object
                cJSON *location = cJSON_GetObjectItem(result, "location");
                cJSON *name = NULL;
                cJSON *Weather = NULL;
                cJSON *temperature = NULL;
                cJSON *code = NULL;
                if(location != NULL)
                {
                    name = cJSON_GetObjectItem(location, "name");
                    if(name != NULL && cJSON_IsString(name))
                    {
                        ESP_LOGI(TAG, "Location: %s", name->valuestring);
                    }
                }

                // Parse "now" object
                cJSON *now = cJSON_GetObjectItem(result, "now");
                if(now != NULL)
                {
                    Weather = cJSON_GetObjectItem(now, "text");
                    temperature = cJSON_GetObjectItem(now, "temperature");
                    code = cJSON_GetObjectItem(now, "temperature");

                    if(Weather != NULL && cJSON_IsString(Weather))
                    {
                        ESP_LOGI(TAG, "Weather: %s", Weather->valuestring);
                    }
                    if(temperature != NULL && cJSON_IsString(temperature))
                    {
                        ESP_LOGI(TAG, "Temperature: %s°C", temperature->valuestring);
                    }
                    if(code != NULL && cJSON_IsString(code))
                    {
                        ESP_LOGI(TAG, "Code: %s", code->valuestring);
                    }
                }

                // Parse "last_update"
                cJSON *last_update = cJSON_GetObjectItem(result, "last_update");
                if(last_update != NULL && cJSON_IsString(last_update))
                {
                    ESP_LOGI(TAG, "Last Update: %s", last_update->valuestring);
                }

                if(callback)
                {
                    callback(name && cJSON_IsString(name) ? name->valuestring : "city NA",
                             temperature && cJSON_IsString(temperature) ? temperature->valuestring : "temp NA",
                             Weather && cJSON_IsString(Weather) ? Weather->valuestring : "status NA",
                             code && cJSON_IsString(code) ? code->valuestring : "99");
                }
            }
        }

        // Free the JSON object
        cJSON_Delete(root);
    }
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

static void weather_request_callback(char *city_str, char *temp_str, char *status_str, char *code_str)
{
    if(!objects.weather_city || !objects.weather_temperature || !objects.weather_status || !objects.weather_img) return;

    lv_label_set_text(objects.weather_city, city_str);
    lv_label_set_text_fmt(objects.weather_temperature, "%s °C", temp_str);
    lv_label_set_text(objects.weather_status, status_str);

    int code = atoi(code_str);
    if(code >= 0 || code <= 38)
    {
        lv_img_set_src(objects.weather_img, weather_img[code]);
    }
    else
    {
        lv_img_set_src(objects.weather_img, &img_99_2x);
    }
}

void action_weather_view_loaded(lv_event_t *e)
{
    weather_request(weather_request_callback);
}