#include "driver_iic.h"

i2c_master_bus_handle_t tool_bus_handle = NULL;

esp_err_t driver_iic_init(void)
{
    static bool is_inited = false;
    esp_err_t ret = ESP_OK;

    if(is_inited) return ESP_OK;

    i2c_master_bus_config_t i2c_bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = BSP_I2C_NUM,
        .scl_io_num = BSP_I2C_SCL,
        .sda_io_num = BSP_I2C_SDA,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ret = i2c_new_master_bus(&i2c_bus_config, &tool_bus_handle);

    if(ret == ESP_OK) is_inited = true;
    return ret;
}
