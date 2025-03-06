#include "driver_iic.h"

esp_err_t driver_iic_init(void)
{
    static bool is_inited = false;
    esp_err_t ret = ESP_OK;

    if(is_inited) return ESP_OK;

    i2c_config_t i2c_conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = BSP_I2C_SDA,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_io_num = BSP_I2C_SCL,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = BSP_I2C_FREQ_HZ};
    i2c_param_config(BSP_I2C_NUM, &i2c_conf);
    ret = i2c_driver_install(BSP_I2C_NUM, i2c_conf.mode, 0, 0, 0);

    if(ret == ESP_OK) is_inited = true;
    return ret;
}
