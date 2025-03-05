#include "driver_pca9557.h"

#define PCA9557_INPUT_PORT              0x00
#define PCA9557_OUTPUT_PORT             0x01
#define PCA9557_POLARITY_INVERSION_PORT 0x02
#define PCA9557_CONFIGURATION_PORT      0x03

#define SET_BITS(_m, _s, _v)  ((_v) ? (_m)|((_s)) : (_m)&~((_s)))

static i2c_master_dev_handle_t dev_handle = NULL;

esp_err_t pca9557_register_read(uint8_t reg_addr, uint8_t *data, size_t len)
{
    //return i2c_master_write_read_device(BSP_I2C_NUM, PCA9557_ADDR,  &reg_addr, 1, data, len, 1000 / portTICK_PERIOD_MS);
    return i2c_master_transmit_receive(dev_handle,&reg_addr,1,data, len, 1000);
}

esp_err_t pca9557_register_write_byte(uint8_t reg_addr, uint8_t data)
{
    uint8_t write_buf[2] = {reg_addr, data};

    //return i2c_master_write_to_device(BSP_I2C_NUM, PCA9557_ADDR, write_buf, sizeof(write_buf), 1000 / portTICK_PERIOD_MS);
    return i2c_master_transmit(dev_handle, write_buf, sizeof(write_buf), 1000);
}

void pca9557_init(void)
{
    driver_iic_init();

    i2c_device_config_t i2c_dev_conf = {
        .scl_speed_hz = BSP_I2C_FREQ_HZ,
        .device_address = PCA9557_ADDR,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(tool_bus_handle, &i2c_dev_conf, &dev_handle));

    // 写入控制引脚默认值 DVP_PWDN=1  PA_EN = 0  LCD_CS = 1
    pca9557_register_write_byte(PCA9557_OUTPUT_PORT, 0x05);
    // 把PCA9557芯片的IO1 IO1 IO2设置为输出 其它引脚保持默认的输入
    pca9557_register_write_byte(PCA9557_CONFIGURATION_PORT, 0xf8);
}

// 设置PCA9557芯片的某个IO引脚输出高低电平
esp_err_t pca9557_set_output_state(uint8_t gpio_bit, uint8_t level)
{
    uint8_t data;
    esp_err_t res = ESP_FAIL;

    pca9557_register_read(PCA9557_OUTPUT_PORT, &data, 1);
    res = pca9557_register_write_byte(PCA9557_OUTPUT_PORT, SET_BITS(data, gpio_bit, level));

    return res;
}

void lcd_cs(uint8_t level)
{
    pca9557_set_output_state(LCD_CS_GPIO, level);
}