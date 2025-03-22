#include "actions.h"
#include "images.h"
#include "screens.h"
#include "eez-flow.h"
#include "driver_usb_sdcard.h"
#include "vars.h"
#include "esp_log.h"
#include "file_explorer.h"
#include "wifi_station.h"

static const char *TAG = "eez_actions";

static void usb_sdcard_status_cb(bool status)
{
    static bool last_status = false;

    if(last_status && (!status))
    {
        last_status = false;
        set_var_usb_disk_exit(true);
    }
    last_status = status;
}
void action_usb_disk_loaded(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_obj_t *gif_obj = lv_gif_create(obj);
    lv_gif_set_src(gif_obj, &img_file_transfer_320x240);
    lv_obj_set_style_align(gif_obj, LV_ALIGN_CENTER, LV_PART_MAIN | LV_STATE_DEFAULT);

    driver_usb_sdcard_init(usb_sdcard_status_cb);
}

void action_usb_disk_unloaded(lv_event_t *e)
{
    driver_usb_sdcard_uninit();
}

void action_usb_disk_pressed(lv_event_t *e)
{
    eez_flow_set_screen(SCREEN_ID_MAIN, LV_SCR_LOAD_ANIM_NONE, 0, 0);
}

void action_explorer_loaded(lv_event_t *e)
{
    file_explorer_show("A:/data");
}

void action_todo_loaded(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_obj_t *gif_obj = lv_gif_create(obj);
    lv_gif_set_src(gif_obj, &img_coding_320x240);
    lv_obj_set_style_align(gif_obj, LV_ALIGN_CENTER, LV_PART_MAIN | LV_STATE_DEFAULT);
}

void action_wifi_setting_new(lv_event_t *e)
{
    if((!objects.wifi_ssid) || (!objects.wifi_pwd)) return;

    wifi_station_set_new(lv_textarea_get_text(objects.wifi_ssid), lv_textarea_get_text(objects.wifi_pwd));
}