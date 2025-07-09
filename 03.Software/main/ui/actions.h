#ifndef EEZ_LVGL_UI_EVENTS_H
#define EEZ_LVGL_UI_EVENTS_H

#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

extern void action_usb_disk_loaded(lv_event_t * e);
extern void action_usb_disk_pressed(lv_event_t * e);
extern void action_explorer_loaded(lv_event_t * e);
extern void action_ui_burner_loaded(lv_event_t * e);
extern void action_ui_burner_btn_start(lv_event_t * e);
extern void action_ui_burner_unloaded(lv_event_t * e);
extern void action_todo_loaded(lv_event_t * e);
extern void action_wifi_setting_new(lv_event_t * e);
extern void action_weather_view_loaded(lv_event_t * e);
extern void action_music_loaded(lv_event_t * e);
extern void action_music_unload_start(lv_event_t * e);
extern void action_music_button_next(lv_event_t * e);
extern void action_music_button_pre(lv_event_t * e);
extern void action_music_button_pause(lv_event_t * e);
extern void action_music_vol_changed(lv_event_t * e);
extern void action_music_list_changed(lv_event_t * e);
extern void action_ui_main_loaded(lv_event_t * e);
extern void action_ui_main_unload_start(lv_event_t * e);
extern void action_usb_disk_unlosd_start(lv_event_t * e);


#ifdef __cplusplus
}
#endif

#endif /*EEZ_LVGL_UI_EVENTS_H*/