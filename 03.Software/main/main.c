#include "driver_iic.h"
#include "driver_pca9557.h"
#include "lvgl_helper.h"

void app_main(void)
{
    driver_iic_init();
    pca9557_init();
    lvgl_helper();
}
