
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_ota_ops.h"

#include "sdcard.h"

#include "rts_link_task.h"

#include "pika_flasher_support.h"
#include "pika_fs_support.h"
#include "pika_support.h"
#include "lvgl_helper.h"
#include "driver_iic.h"
#include "driver_pca9557.h"
#include "wifi_station.h"

#if CONFIG_RTS_LINK_SWDHOST_SELFTEST
#include "test_swdhost_device.h"
#endif

#if CONFIG_RTS_LINK_CONSOLE_ENABLE
#include "pika_shell_support.h"
#endif

#define TASK_LVGL_EEZ_NAME       "task_lvgl_eez"
#define TASK_LVGL_EEZ_STACK_SIZE (8 * 1024)
#define TASK_LVGL_EEZ_PRIO       (10)

namespace {

const char *kTag = "app";

// The interpreter root takes a single hook, so every module adds its commands
// here.
void register_board_commands(void *root)
{
    pika_fs_register_commands(root);
    pika_flasher_support_register_commands(root);
#if CONFIG_RTS_LINK_SWDHOST_SELFTEST
    swdhost_selftest_register_commands(root);
#endif
}

void confirm_running_ota_image()
{
    const esp_partition_t *running_partition = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    esp_err_t err = esp_ota_get_state_partition(running_partition, &state);
    if (err == ESP_ERR_NOT_FOUND) {
        return;
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "cannot read OTA image state: %s", esp_err_to_name(err));
        return;
    }
    if (state != ESP_OTA_IMG_PENDING_VERIFY) {
        return;
    }

    err = esp_ota_mark_app_valid_cancel_rollback();
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "cannot confirm new OTA image: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(kTag, "new OTA image confirmed");
    }
}

} // namespace

extern "C" void app_main(void)
{
#if CONFIG_RTS_LINK_SDCARD_ENABLE
    if (!app::SdCard::init()) {
        ESP_LOGW(kTag, "SD/TF card unavailable");
    }
#if CONFIG_RTS_LINK_SDCARD_SELFTEST
    else if (!app::SdCard::self_test()) {
        ESP_LOGE(kTag, "SD/TF card self test failed");
    }
#endif
#endif

    if (rtslink::rts_link_start_task() != ESP_OK) {
        ESP_LOGE(kTag, "rts_link init failed");
        return;
    }

    // PikaPython runs whether or not the console is enabled: the interpreter is
    // created here, the REPL is what the Kconfig switch adds. The file-system
    // port also defines strong pika_platform_f* symbols, so hooking it in keeps
    // that object in the link.
    pika_support_init();
    pika_flasher_support_init(&rtslink::rts_link_host());
    pika_support_set_root_hook(register_board_commands);

#if CONFIG_RTS_LINK_SWDHOST_SELFTEST
    swdhost_selftest_init(&rtslink::rts_link_probe());
#endif

#if CONFIG_RTS_LINK_CONSOLE_ENABLE
    // Own task: the REPL blocks on the console port, and the DAP loop blocks on
    // the USB request semaphore, so neither may run inside app_main.
    pika_shell_start();
#endif

    driver_iic_init();
    pca9557_init();
    lvgl_helper();

    // Bring up WiFi after LVGL has allocated its DMA draw buffers: the WiFi
    // driver claims a large part of the internal DMA-capable heap at init.
    const esp_err_t wifi_err = wifi_station_init();
    if (wifi_err != ESP_OK) {
        ESP_LOGW(kTag, "WiFi init failed: %s", esp_err_to_name(wifi_err));
    }

    if (xTaskCreatePinnedToCore(lvgl_helper_eez_task, TASK_LVGL_EEZ_NAME,
                                TASK_LVGL_EEZ_STACK_SIZE, NULL, TASK_LVGL_EEZ_PRIO,
                                NULL, 0) != pdPASS) {
        ESP_LOGE(kTag, "cannot create LVGL task");
        return;
    }

    confirm_running_ota_image();
}
