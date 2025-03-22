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

#ifndef EXT_IMG_DESC_T
#define EXT_IMG_DESC_T
typedef struct _ext_img_desc_t {
    const char *name;
    const lv_img_dsc_t *img_dsc;
} ext_img_desc_t;
#endif

extern const ext_img_desc_t images[20];


#ifdef __cplusplus
}
#endif

#endif /*EEZ_LVGL_UI_IMAGES_H*/