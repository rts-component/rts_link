#ifndef _DRIVER_PCA9557_H_
#define _DRIVER_PCA9557_H_
#include "driver_iic.h"

#define PCA9557_ADDR  0x19

#define LCD_CS_GPIO   BIT(0) // PCA9557_GPIO_NUM_1
#define PA_EN_GPIO    BIT(1) // PCA9557_GPIO_NUM_2
#define DVP_PWDN_GPIO BIT(2) // PCA9557_GPIO_NUM_3

void pca9557_init(void);

void lcd_cs(uint8_t level);

#endif