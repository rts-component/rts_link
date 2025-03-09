#include "driver_iic.h"
#include "driver_pca9557.h"
#include "lvgl_helper.h"
#include "driver_sdcard.h"

#define TASK_LVGL_EEZ_NAME       "task_lvgl_eez"
#define TASK_LVGL_EEZ_STACK_SIZE (8 * 1024)
#define TASK_LVGL_EEZ_PRIO       (10)


void app_main(void)
{
    driver_iic_init();
    pca9557_init();
    lvgl_helper();
    driver_sdcard_init();

    xTaskCreate(lvgl_helper_eez_task, TASK_LVGL_EEZ_NAME, TASK_LVGL_EEZ_STACK_SIZE, NULL, TASK_LVGL_EEZ_PRIO, NULL);
}
