#include "driver_pca9557.h"

#define PCA9557_INPUT_PORT              0x00
#define PCA9557_OUTPUT_PORT             0x01
#define PCA9557_POLARITY_INVERSION_PORT 0x02
#define PCA9557_CONFIGURATION_PORT      0x03

#define SET_BITS(_m, _s, _v)            ((_v) ? (_m) | ((_s)) : (_m) & ~((_s)))

#define PCA9557_I2C_TIMEOUT_MS          1000

static i2c_master_dev_handle_t pca9557_dev_handle = NULL;

static esp_err_t pca9557_get_dev(i2c_master_dev_handle_t *dev)
{
    esp_err_t ret = driver_iic_init();

    if(ret != ESP_OK) return ret;

    if(pca9557_dev_handle == NULL)
    {
        i2c_device_config_t dev_conf = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = PCA9557_ADDR,
            .scl_speed_hz = BSP_I2C_FREQ_HZ,
        };
        ret = i2c_master_bus_add_device(driver_iic_get_bus(), &dev_conf, &pca9557_dev_handle);
        if(ret != ESP_OK) return ret;
    }

    *dev = pca9557_dev_handle;
    return ESP_OK;
}

esp_err_t pca9557_register_read(uint8_t reg_addr, uint8_t *data, size_t len)
{
    i2c_master_dev_handle_t dev;
    esp_err_t ret = pca9557_get_dev(&dev);

    if(ret != ESP_OK) return ret;

    return i2c_master_transmit_receive(dev, &reg_addr, 1, data, len, PCA9557_I2C_TIMEOUT_MS);
}

// 给PCA9557的寄存器写值
esp_err_t pca9557_register_write_byte(uint8_t reg_addr, uint8_t data)
{
    i2c_master_dev_handle_t dev;
    esp_err_t ret = pca9557_get_dev(&dev);

    if(ret != ESP_OK) return ret;

    uint8_t write_buf[2] = {reg_addr, data};

    return i2c_master_transmit(dev, write_buf, sizeof(write_buf), PCA9557_I2C_TIMEOUT_MS);
}

void pca9557_init(void)
{
    driver_iic_init();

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