#ifndef EEZ_LVGL_UI_SCREENS_H
#define EEZ_LVGL_UI_SCREENS_H

#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _objects_t {
    lv_obj_t *logo;
    lv_obj_t *main;
    lv_obj_t *explorer;
    lv_obj_t *usb_disk;
    lv_obj_t *burner;
    lv_obj_t *about;
    lv_obj_t *todo;
    lv_obj_t *ai_chatbot;
    lv_obj_t *weather;
    lv_obj_t *wifi_setting;
    lv_obj_t *weather_view;
    lv_obj_t *music;
    lv_obj_t *obj0;
    lv_obj_t *obj1;
    lv_obj_t *obj2;
    lv_obj_t *obj3;
    lv_obj_t *obj4;
    lv_obj_t *obj5;
    lv_obj_t *obj6;
    lv_obj_t *obj7;
    lv_obj_t *obj8;
    lv_obj_t *obj9;
    lv_obj_t *obj10;
    lv_obj_t *obj11;
    lv_obj_t *obj12;
    lv_obj_t *wifi_ssid;
    lv_obj_t *wifi_pwd;
    lv_obj_t *obj13;
    lv_obj_t *keyboard;
    lv_obj_t *obj14;
    lv_obj_t *obj15;
    lv_obj_t *obj16;
    lv_obj_t *obj17;
    lv_obj_t *obj18;
    lv_obj_t *obj19;
    lv_obj_t *music_dropdown;
    lv_obj_t *music_vol;
    lv_obj_t *obj20;
    lv_obj_t *obj21;
    lv_obj_t *obj22;
    lv_obj_t *obj23;
    lv_obj_t *obj24;
    lv_obj_t *obj25;
    lv_obj_t *obj26;
    lv_obj_t *obj27;
    lv_obj_t *obj28;
    lv_obj_t *obj29;
    lv_obj_t *obj30;
    lv_obj_t *obj31;
    lv_obj_t *flm_file_name;
    lv_obj_t *hex_file_name;
    lv_obj_t *hex_check_sum;
    lv_obj_t *hex_md5;
    lv_obj_t *success_count;
    lv_obj_t *burner_status;
    lv_obj_t *obj32;
    lv_obj_t *obj33;
    lv_obj_t *obj34;
    lv_obj_t *obj35;
    lv_obj_t *obj36;
    lv_obj_t *obj37;
    lv_obj_t *obj38;
    lv_obj_t *obj39;
    lv_obj_t *ai_chat_emoji;
    lv_obj_t *ai_chat_text;
    lv_obj_t *weather_img;
    lv_obj_t *weather_city;
    lv_obj_t *weather_temperature;
    lv_obj_t *weather_status;
    lv_obj_t *music_bk_img;
    lv_obj_t *music_close_text;
    lv_obj_t *obj40;
    lv_obj_t *music_vol_text;
    lv_obj_t *music_pre_text;
    lv_obj_t *music_play_pause_text;
    lv_obj_t *music_next_text;
    lv_obj_t *music_list_text;
} objects_t;

extern objects_t objects;

enum ScreensEnum {
    SCREEN_ID_LOGO = 1,
    SCREEN_ID_MAIN = 2,
    SCREEN_ID_EXPLORER = 3,
    SCREEN_ID_USB_DISK = 4,
    SCREEN_ID_BURNER = 5,
    SCREEN_ID_ABOUT = 6,
    SCREEN_ID_TODO = 7,
    SCREEN_ID_AI_CHATBOT = 8,
    SCREEN_ID_WEATHER = 9,
    SCREEN_ID_WIFI_SETTING = 10,
    SCREEN_ID_WEATHER_VIEW = 11,
    SCREEN_ID_MUSIC = 12,
};

void create_screen_logo();
void delete_screen_logo();
void tick_screen_logo();

void create_screen_main();
void delete_screen_main();
void tick_screen_main();

void create_screen_explorer();
void delete_screen_explorer();
void tick_screen_explorer();

void create_screen_usb_disk();
void delete_screen_usb_disk();
void tick_screen_usb_disk();

void create_screen_burner();
void delete_screen_burner();
void tick_screen_burner();

void create_screen_about();
void delete_screen_about();
void tick_screen_about();

void create_screen_todo();
void delete_screen_todo();
void tick_screen_todo();

void create_screen_ai_chatbot();
void delete_screen_ai_chatbot();
void tick_screen_ai_chatbot();

void create_screen_weather();
void delete_screen_weather();
void tick_screen_weather();

void create_screen_wifi_setting();
void delete_screen_wifi_setting();
void tick_screen_wifi_setting();

void create_screen_weather_view();
void delete_screen_weather_view();
void tick_screen_weather_view();

void create_screen_music();
void delete_screen_music();
void tick_screen_music();

void create_screen_by_id(enum ScreensEnum screenId);
void delete_screen_by_id(enum ScreensEnum screenId);
void tick_screen_by_id(enum ScreensEnum screenId);
void tick_screen(int screen_index);

void create_screens();


#ifdef __cplusplus
}
#endif

#endif /*EEZ_LVGL_UI_SCREENS_H*/