#include "driver_iic.h"

static i2c_master_bus_handle_t i2c_bus_handle = NULL;

esp_err_t driver_iic_init(void)
{
    esp_err_t ret = ESP_OK;

    if(i2c_bus_handle) return ESP_OK;

    i2c_master_bus_config_t i2c_conf = {
        .i2c_port = BSP_I2C_NUM,
        .sda_io_num = BSP_I2C_SDA,
        .scl_io_num = BSP_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = {
            .enable_internal_pullup = true,
        },
    };
    ret = i2c_new_master_bus(&i2c_conf, &i2c_bus_handle);

    return ret;
}

i2c_master_bus_handle_t driver_iic_get_bus(void)
{
    return i2c_bus_handle;
}
