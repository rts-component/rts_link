#include "actions.h"
#include "images.h"
#include "screens.h"
#include "eez-flow.h"
#include "vars.h"
#include "cherryUSB_msc.h"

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
    switch(event)
    {
    case USBD_EVENT_RESET:
        break;
    case USBD_EVENT_CONNECTED:
        break;
    case USBD_EVENT_DISCONNECTED:
        break;
    case USBD_EVENT_RESUME:
        break;
    case USBD_EVENT_SUSPEND:
    set_var_usb_disk_exit(true);
        break;
    case USBD_EVENT_CONFIGURED:
        break;
    case USBD_EVENT_SET_REMOTE_WAKEUP:
        break;
    case USBD_EVENT_CLR_REMOTE_WAKEUP:
        break;

    default:
        break;
    }
}

void action_usb_disk_loaded(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_obj_t *gif_obj = lv_gif_create(obj);
    lv_gif_set_src(gif_obj, &img_file_transfer_320x240);
    lv_obj_set_style_align(gif_obj, LV_ALIGN_CENTER, LV_PART_MAIN | LV_STATE_DEFAULT);

    //driver_usb_sdcard_init(usb_sdcard_status_cb);
    cherryUSB_msc_init(usbd_event_handler);
}

void action_usb_disk_unloaded(lv_event_t *e)
{
    //driver_usb_sdcard_uninit();
    cherryUSB_msc_deinit();
}

void action_usb_disk_pressed(lv_event_t *e)
{
    eez_flow_set_screen(SCREEN_ID_MAIN, LV_SCR_LOAD_ANIM_NONE, 0, 0);
}