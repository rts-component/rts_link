#include "actions.h"
#include "images.h"
#include "screens.h"
#include "eez-flow.h"
#include "vars.h"
#include "cherryUSB_msc.h"
#include "usbd_core.h"
#include "esp_log.h"

static const char *TAG = "action_usb_disk";

static bool usb_disk_exit = false;

bool get_var_usb_disk_exit()
{
    return usb_disk_exit;
}

void set_var_usb_disk_exit(bool value)
{
    usb_disk_exit = value;
}

static void usbd_event_handler(uint8_t busid, uint8_t event)
{
    (void)busid;
    if(event == USBD_EVENT_SUSPEND)
    {
        set_var_usb_disk_exit(true);
    }
}

void action_usb_disk_loaded(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
#if LV_USE_GIF
    lv_obj_t *gif_obj = lv_gif_create(obj);
    if(gif_obj != NULL)
    {
        lv_gif_set_color_format(gif_obj, LV_COLOR_FORMAT_RGB565);
        lv_gif_set_src(gif_obj, &img_file_transfer_320x240);
        if(lv_gif_is_loaded(gif_obj))
        {
            lv_gif_set_loop_count(gif_obj, 0);
            ESP_LOGI(TAG, "GIF loaded");
        }
        else
        {
            ESP_LOGE(TAG, "cannot load transfer GIF");
        }
        lv_obj_center(gif_obj);
    }
    else
    {
        ESP_LOGE(TAG, "cannot create GIF widget");
    }
#else
    lv_obj_t *img_obj = lv_image_create(obj);
    lv_image_set_src(img_obj, &img_file_transfer_320x240);
    lv_obj_center(img_obj);
#endif

    set_var_usb_disk_exit(false);
    if(!cherryUSB_msc_init(usbd_event_handler))
    {
        ESP_LOGE(TAG, "cannot enter USB mass storage mode");
        set_var_usb_disk_exit(true);
    }
}

void action_usb_disk_unlosd_start(lv_event_t *e)
{
    (void)e;
    cherryUSB_msc_deinit();
}

void action_usb_disk_pressed(lv_event_t *e)
{
    (void)e;
    set_var_usb_disk_exit(true);
}
