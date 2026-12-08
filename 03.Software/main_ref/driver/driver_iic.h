#ifndef __DRIVER_IIC_H__
#define __DRIVER_IIC_H__
#include "driver/i2c_master.h"
#include "driver/gpio.h"

#define BSP_I2C_NUM     (0)
#define BSP_I2C_FREQ_HZ (400 * 1000)
#define BSP_I2C_SDA     (GPIO_NUM_1)
#define BSP_I2C_SCL     (GPIO_NUM_2)

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t driver_iic_init(void);
i2c_master_bus_handle_t driver_iic_get_bus(void);

#ifdef __cplusplus
}
#endif

#endif