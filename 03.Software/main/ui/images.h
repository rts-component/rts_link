#ifndef EEZ_LVGL_UI_IMAGES_H
#define EEZ_LVGL_UI_IMAGES_H

#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const lv_img_dsc_t img_stick_man_fight;
extern const lv_img_dsc_t img_stick_man_fight2;
extern const lv_img_dsc_t img_background;
extern const lv_img_dsc_t img_chip_64x64;
extern const lv_img_dsc_t img_folder_64x64;
extern const lv_img_dsc_t img_info_64x64;
extern const lv_img_dsc_t img_usb_disk_64x64;
extern const lv_img_dsc_t img_wifi;
extern const lv_img_dsc_t img_music_64x64;
extern const lv_img_dsc_t img_camera_64x64;
extern const lv_img_dsc_t img_computer_96x96;
extern const lv_img_dsc_t img_file_64x64;
extern const lv_img_dsc_t img_sdcard_96x96;
extern const lv_img_dsc_t img_file_transfer_320x240;
extern const lv_img_dsc_t img_return_32x32;
extern const lv_img_dsc_t img_voice_message_64x64;
extern const lv_img_dsc_t img_cube_64x64;
extern const lv_img_dsc_t img_coding_320x240;
extern const lv_img_dsc_t img_wifi_32x32;
extern const lv_img_dsc_t img_aichat_64x64;
extern const lv_img_dsc_t img_weather_64x64;
extern const lv_img_dsc_t img_0_2x;
extern const lv_img_dsc_t img_1_2x;
extern const lv_img_dsc_t img_2_2x;
extern const lv_img_dsc_t img_3_2x;
extern const lv_img_dsc_t img_4_2x;
extern const lv_img_dsc_t img_5_2x;
extern const lv_img_dsc_t img_6_2x;
extern const lv_img_dsc_t img_7_2x;
extern const lv_img_dsc_t img_8_2x;
extern const lv_img_dsc_t img_9_2x;
extern const lv_img_dsc_t img_10_2x;
extern const lv_img_dsc_t img_11_2x;
extern const lv_img_dsc_t img_12_2x;
extern const lv_img_dsc_t img_13_2x;
extern const lv_img_dsc_t img_14_2x;
extern const lv_img_dsc_t img_15_2x;
extern const lv_img_dsc_t img_16_2x;
extern const lv_img_dsc_t img_17_2x;
extern const lv_img_dsc_t img_18_2x;
extern const lv_img_dsc_t img_19_2x;
extern const lv_img_dsc_t img_20_2x;
extern const lv_img_dsc_t img_21_2x;
extern const lv_img_dsc_t img_22_2x;
extern const lv_img_dsc_t img_23_2x;
extern const lv_img_dsc_t img_24_2x;
extern const lv_img_dsc_t img_25_2x;
extern const lv_img_dsc_t img_26_2x;
extern const lv_img_dsc_t img_27_2x;
extern const lv_img_dsc_t img_28_2x;
extern const lv_img_dsc_t img_29_2x;
extern const lv_img_dsc_t img_30_2x;
extern const lv_img_dsc_t img_31_2x;
extern const lv_img_dsc_t img_32_2x;
extern const lv_img_dsc_t img_33_2x;
extern const lv_img_dsc_t img_34_2x;
extern const lv_img_dsc_t img_35_2x;
extern const lv_img_dsc_t img_36_2x;
extern const lv_img_dsc_t img_37_2x;
extern const lv_img_dsc_t img_38_2x;
extern const lv_img_dsc_t img_99_2x;
extern const lv_img_dsc_t img_next_32x32;
extern const lv_img_dsc_t img_previous_32x32;
extern const lv_img_dsc_t img_pause_32x32;
extern const lv_img_dsc_t img_repeat_32x32;
extern const lv_img_dsc_t img_list_32x32;
extern const lv_img_dsc_t img_jay_chou0_320x240;
extern const lv_img_dsc_t img_jay_chou1_320x240;
extern const lv_img_dsc_t img_jay_chou2_320x240;
extern const lv_img_dsc_t img_jay_chou3_320x240;
extern const lv_img_dsc_t img_jay_chou4_320x240;

#ifndef EXT_IMG_DESC_T
#define EXT_IMG_DESC_T
typedef struct _ext_img_desc_t {
    const char *name;
    const lv_img_dsc_t *img_dsc;
} ext_img_desc_t;
#endif

extern const ext_img_desc_t images[71];


#ifdef __cplusplus
}
#endif

#endif /*EEZ_LVGL_UI_IMAGES_H*/