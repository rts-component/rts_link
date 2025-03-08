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

#ifndef EXT_IMG_DESC_T
#define EXT_IMG_DESC_T
typedef struct _ext_img_desc_t {
    const char *name;
    const lv_img_dsc_t *img_dsc;
} ext_img_desc_t;
#endif

extern const ext_img_desc_t images[8];


#ifdef __cplusplus
}
#endif

#endif /*EEZ_LVGL_UI_IMAGES_H*/