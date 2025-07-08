#include "driver_iic.h"
#include "driver_pca9557.h"
#include "lvgl_helper.h"
#include "driver_sdcard.h"
#include "wifi_station.h"
#include "esp_netif_sntp.h"
#include "esp_log.h"
#include "cherry_usb_cfg.h"

static const char *TAG = "main";

#define TASK_LVGL_EEZ_NAME       "task_lvgl_eez"
#define TASK_LVGL_EEZ_STACK_SIZE (8 * 1024)
#define TASK_LVGL_EEZ_PRIO       (10)

void cherryUSB_msc_init(void);

void app_main(void)
{
    driver_iic_init();
    pca9557_init();
    lvgl_helper();
    driver_sdcard_init();
    
    wifi_station_init();

    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_netif_sntp_init(&config);

    xTaskCreate(lvgl_helper_eez_task, TASK_LVGL_EEZ_NAME, TASK_LVGL_EEZ_STACK_SIZE, NULL, TASK_LVGL_EEZ_PRIO, NULL);
    cherry_usb_task_create();
}
