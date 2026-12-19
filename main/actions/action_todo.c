#include "actions.h"
#include "images.h"
#include "screens.h"

void action_todo_loaded(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
#if LV_USE_GIF
    lv_obj_t *gif_obj = lv_gif_create(obj);
    lv_gif_set_src(gif_obj, &img_coding_320x240);
    lv_obj_center(gif_obj);
#else
    lv_obj_t *img_obj = lv_image_create(obj);
    lv_image_set_src(img_obj, &img_coding_320x240);
    lv_obj_center(img_obj);
#endif
}