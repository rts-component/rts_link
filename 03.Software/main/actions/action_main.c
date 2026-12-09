#include "actions.h"
//#include "cherry_usb_cfg.h"
#include "esp_log.h"

#define TAG "action main"

void action_ui_main_loaded(lv_event_t *e)
{
    ESP_LOGI(TAG,"loaded");
    //cherry_usb_task_create();
}

void action_ui_main_unload_start(lv_event_t *e)
{
    ESP_LOGI(TAG,"unload start");
    //cherry_usb_task_delete();
}