#include "actions.h"
#include "action_firmware_update.h"
#include "esp_log.h"

#define TAG "action main"

// The CMSIS-DAP / CDC USB device is owned by the rts_link task for the whole
// lifetime of the firmware, so switching screens does not tear it down.
void action_ui_main_loaded(lv_event_t *e)
{
    (void)e;
    ESP_LOGI(TAG,"loaded");
    firmware_update_add_main_entry(lv_event_get_target(e));
}

void action_ui_main_unload_start(lv_event_t *e)
{
    (void)e;
    ESP_LOGI(TAG,"unload start");
}