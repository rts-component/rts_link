#ifndef _DRIVER_PCA9557_H_
#define _DRIVER_PCA9557_H_
#include "driver_iic.h"

#define PCA9557_ADDR  0x19

#define LCD_CS_GPIO   BIT(0) // PCA9557_IO0
#define PA_EN_GPIO    BIT(1) // PCA9557_IO1
#define DVP_PWDN_GPIO BIT(2) // PCA9557_IO2

#ifdef __cplusplus
extern "C" {
#endif

void pca9557_init(void);
esp_err_t pca9557_set_output_state(uint8_t gpio_bit, uint8_t level);

#ifdef __cplusplus
}
#endif

#endif