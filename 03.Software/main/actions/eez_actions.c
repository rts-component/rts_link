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

#include "weather_request.h"
#include "images.h"
const lv_img_dsc_t *weather_img[] =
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
    lv_label_set_text_fmt(objects.weather_temperature, "%s °C",temp_str);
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