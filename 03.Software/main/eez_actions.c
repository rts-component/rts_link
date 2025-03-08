#include "actions.h"
#include "images.h"
#include "screens.h"
#include "eez-flow.h"

void tusb_msc_init(void);
void tusb_msc_uninit(void);

void action_usb_disk_loaded(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_obj_t *gif_obj = lv_gif_create(obj);
    lv_gif_set_src(gif_obj, &img_file_transfer_320x240);
    lv_obj_set_style_align(gif_obj, LV_ALIGN_CENTER, LV_PART_MAIN | LV_STATE_DEFAULT);
    
    tusb_msc_init();
}

void action_usb_disk_unloaded(lv_event_t *e)
{
    tusb_msc_uninit();
}

void action_usb_disk_pressed(lv_event_t *e) 
{
    eez_flow_set_screen(SCREEN_ID_MAIN,LV_SCR_LOAD_ANIM_NONE,0,0);
}