#include "actions.h"
#include "images.h"
#include "screens.h"
#include "eez-flow.h"
#include "vars.h"
#include "esp_log.h"
#include "wifi_station.h"

static const char *TAG = "action_wifi_setting";

void action_wifi_setting_new(lv_event_t *e)
{
    if((!objects.wifi_ssid) || (!objects.wifi_pwd)) return;

    const char *ssid = lv_textarea_get_text(objects.wifi_ssid);
    const char *password = lv_textarea_get_text(objects.wifi_pwd);
    esp_err_t err = wifi_station_set_new(ssid, password);
    if(err != ESP_OK)
    {
        ESP_LOGE(TAG, "cannot connect to wifi: %s", esp_err_to_name(err));
    }
    else
    {
        ESP_LOGI(TAG, "connecting to '%s'", ssid);
    }
}