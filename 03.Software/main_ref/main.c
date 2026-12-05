#include "driver_iic.h"
#include "driver_pca9557.h"
#include "lvgl_helper.h"
#include "driver_sdcard.h"
#include "wifi_station.h"
#include "esp_netif_sntp.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "DAP.h"

static const char *TAG = "main";

#define TASK_LVGL_EEZ_NAME       "task_lvgl_eez"
#define TASK_LVGL_EEZ_STACK_SIZE (8 * 1024)
#define TASK_LVGL_EEZ_PRIO       (10)

void cherryUSB_msc_init(void);

void xxxapp_main(void)
{
    // Initialize NVS
    esp_err_t err = nvs_flash_init();
    if(err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    driver_iic_init();
    pca9557_init();
    DAP_Setup();
    driver_sdcard_init();
    lvgl_helper();

    wifi_station_init();

    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_netif_sntp_init(&config);

    xTaskCreatePinnedToCore(lvgl_helper_eez_task, TASK_LVGL_EEZ_NAME, TASK_LVGL_EEZ_STACK_SIZE, NULL, TASK_LVGL_EEZ_PRIO, NULL,0);
}
