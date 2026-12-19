#include "driver_audio_play.h"

#include "driver/i2s_std.h"
#include "driver_iic.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_err.h"
#include "esp_log.h"

#define VOLUME_DEFAULT            50

#define CODEC_DEFAULT_SAMPLE_RATE (48000)
#define CODEC_DEFAULT_BIT_WIDTH   (16)
#define CODEC_DEFAULT_CHANNEL     (2)

#define BSP_I2S_NUM               I2S_NUM_1

#define GPIO_I2S_LRCK             (GPIO_NUM_13)
#define GPIO_I2S_MCLK             (GPIO_NUM_38)
#define GPIO_I2S_SCLK             (GPIO_NUM_14)
#define GPIO_I2S_SDIN             (GPIO_NUM_12)
#define GPIO_I2S_DOUT             (GPIO_NUM_45)
#define GPIO_PWR_CTRL             (GPIO_NUM_NC)

static const char *TAG = "driver_audio_play";

static esp_codec_dev_handle_t play_dev_handle = NULL;
static i2s_chan_handle_t i2s_tx_chan = NULL;
static const audio_codec_data_if_t *i2s_data_if = NULL;
static const audio_codec_if_t *es8311_dev = NULL;
static const audio_codec_ctrl_if_t *i2c_ctrl_if = NULL;
static const audio_codec_gpio_if_t *gpio_if = NULL;

static esp_err_t _audio_player_std_clock(uint32_t rate, uint32_t bits_cfg, i2s_slot_mode_t ch);

static void release_codec(void)
{
    if(play_dev_handle)
    {
        esp_codec_dev_close(play_dev_handle);
        esp_codec_dev_delete(play_dev_handle);
        play_dev_handle = NULL;
    }
    if(es8311_dev)
    {
        audio_codec_delete_codec_if(es8311_dev);
        es8311_dev = NULL;
    }
    if(i2c_ctrl_if)
    {
        audio_codec_delete_ctrl_if(i2c_ctrl_if);
        i2c_ctrl_if = NULL;
    }
    if(gpio_if)
    {
        audio_codec_delete_gpio_if(gpio_if);
        gpio_if = NULL;
    }
    if(i2s_data_if)
    {
        audio_codec_delete_data_if(i2s_data_if);
        i2s_data_if = NULL;
    }
    if(i2s_tx_chan)
    {
        // The codec device closes the data interface (and disables the TX
        // channel) before this runs; on init failure the channel was never
        // enabled. Deleting it directly avoids a second disable.
        i2s_del_channel(i2s_tx_chan);
        i2s_tx_chan = NULL;
    }
}

static esp_err_t I2S_init(void)
{
    if(i2s_tx_chan != NULL)
    {
        return ESP_OK;
    }

    esp_err_t ret = ESP_OK;
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(BSP_I2S_NUM, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    chan_cfg.dma_desc_num = 4;
    chan_cfg.dma_frame_num = 160;
    ret = i2s_new_channel(&chan_cfg, &i2s_tx_chan, NULL);
    if(ret != ESP_OK)
    {
        ESP_LOGE(TAG, "i2s_new_channel failed: %s", esp_err_to_name(ret));
        return ret;
    }

    const i2s_std_config_t std_cfg_default = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(32, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = GPIO_I2S_MCLK,
            .bclk = GPIO_I2S_SCLK,
            .ws = GPIO_I2S_LRCK,
            .dout = GPIO_I2S_DOUT,
            .din = I2S_GPIO_UNUSED,
        },
    };

    ret = i2s_channel_init_std_mode(i2s_tx_chan, &std_cfg_default);
    if(ret != ESP_OK)
    {
        ESP_LOGE(TAG, "i2s channel init failed: %s", esp_err_to_name(ret));
        release_codec();
        return ret;
    }

    audio_codec_i2s_cfg_t i2s_cfg = {
        .port = BSP_I2S_NUM,
        .rx_handle = NULL,
        .tx_handle = i2s_tx_chan,
    };
    i2s_data_if = audio_codec_new_i2s_data(&i2s_cfg);
    if(i2s_data_if == NULL)
    {
        ESP_LOGE(TAG, "audio_codec_new_i2s_data failed");
        release_codec();
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}

static esp_codec_dev_handle_t es8311_init(void)
{
    if(i2s_data_if == NULL)
    {
        if(I2S_init() != ESP_OK)
        {
            return NULL;
        }
    }

    gpio_if = audio_codec_new_gpio();
    if(gpio_if == NULL)
    {
        ESP_LOGE(TAG, "audio_codec_new_gpio failed");
        release_codec();
        return NULL;
    }

    audio_codec_i2c_cfg_t i2c_cfg = {
        .port = BSP_I2C_NUM,
        .addr = ES8311_CODEC_DEFAULT_ADDR,
        .bus_handle = driver_iic_get_bus(),
        .clock_speed_hz = BSP_I2C_FREQ_HZ,
    };
    i2c_ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    if(i2c_ctrl_if == NULL)
    {
        ESP_LOGE(TAG, "audio_codec_new_i2c_ctrl failed");
        release_codec();
        return NULL;
    }

    esp_codec_dev_hw_gain_t gain = {
        .pa_voltage = 5.0,
        .codec_dac_voltage = 3.3,
    };

    es8311_codec_cfg_t es8311_cfg = {
        .ctrl_if = i2c_ctrl_if,
        .gpio_if = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin = GPIO_PWR_CTRL,
        .pa_reverted = false,
        .master_mode = false,
        .use_mclk = true,
        .digital_mic = false,
        .invert_mclk = false,
        .invert_sclk = false,
        .hw_gain = gain,
    };
    es8311_dev = es8311_codec_new(&es8311_cfg);
    if(es8311_dev == NULL)
    {
        ESP_LOGE(TAG, "es8311_codec_new failed");
        release_codec();
        return NULL;
    }

    esp_codec_dev_cfg_t codec_dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = es8311_dev,
        .data_if = i2s_data_if,
    };
    esp_codec_dev_handle_t dev = esp_codec_dev_new(&codec_dev_cfg);
    if(dev == NULL)
    {
        ESP_LOGE(TAG, "esp_codec_dev_new failed");
        release_codec();
    }
    return dev;
}

static esp_err_t _audio_player_mute_fn(AUDIO_PLAYER_MUTE_SETTING setting)
{
    if(play_dev_handle == NULL) return ESP_ERR_INVALID_STATE;

    int volume = 0;
    esp_codec_dev_get_out_vol(play_dev_handle, &volume);
    esp_codec_dev_set_out_mute(play_dev_handle, setting == AUDIO_PLAYER_MUTE);
    if(setting == AUDIO_PLAYER_UNMUTE)
    {
        esp_codec_dev_set_out_vol(play_dev_handle, volume);
    }
    return ESP_OK;
}

static esp_err_t _audio_player_write_fn(const void *audio_buffer, size_t len, size_t *bytes_written, uint32_t timeout_ms)
{
    (void)timeout_ms;
    if(play_dev_handle == NULL)
    {
        *bytes_written = 0;
        return ESP_ERR_INVALID_STATE;
    }
    int ret = esp_codec_dev_write(play_dev_handle, (void *)audio_buffer, len);
    *bytes_written = (ret == ESP_CODEC_DEV_OK) ? len : 0;
    return (ret == ESP_CODEC_DEV_OK) ? ESP_OK : ESP_FAIL;
}

static esp_err_t _audio_player_std_clock(uint32_t rate, uint32_t bits_cfg, i2s_slot_mode_t ch)
{
    if(play_dev_handle == NULL) return ESP_ERR_INVALID_STATE;

    esp_codec_dev_sample_info_t fs = {
        .sample_rate = rate,
        .channel = ch,
        .bits_per_sample = bits_cfg,
    };

    esp_codec_dev_close(play_dev_handle);
    int ret = esp_codec_dev_open(play_dev_handle, &fs);
    return (ret == ESP_CODEC_DEV_OK) ? ESP_OK : ESP_FAIL;
}

esp_err_t driver_audio_init(audio_player_cb_t call_back)
{
    if(play_dev_handle != NULL)
    {
        return ESP_OK;
    }

    play_dev_handle = es8311_init();
    if(play_dev_handle == NULL)
    {
        return ESP_FAIL;
    }

    esp_err_t err = _audio_player_std_clock(CODEC_DEFAULT_SAMPLE_RATE,
                                            CODEC_DEFAULT_BIT_WIDTH,
                                            CODEC_DEFAULT_CHANNEL);
    if(err != ESP_OK)
    {
        ESP_LOGE(TAG, "codec open failed");
        release_codec();
        return err;
    }
    esp_codec_dev_set_out_vol(play_dev_handle, VOLUME_DEFAULT);

    audio_player_config_t player_config = {
        .mute_fn = _audio_player_mute_fn,
        .clk_set_fn = _audio_player_std_clock,
        .write_fn = _audio_player_write_fn,
        .priority = 20,
        .coreID = 0,
        .force_stereo = true,
        .write_fn2 = NULL,
        .write_ctx = NULL,
    };

    err = audio_player_new(player_config);
    if(err != ESP_OK)
    {
        ESP_LOGE(TAG, "audio_player_new failed: %s", esp_err_to_name(err));
        release_codec();
        return err;
    }

    err = audio_player_callback_register(call_back, NULL);
    if(err != ESP_OK)
    {
        ESP_LOGE(TAG, "audio_player_callback_register failed: %s", esp_err_to_name(err));
        audio_player_delete();
        release_codec();
        return err;
    }

    return ESP_OK;
}

void driver_audio_deinit(void)
{
    audio_player_delete();
    release_codec();
}

void driver_audio_set_volume(uint8_t volume)
{
    if(volume > 100)
    {
        volume = 100;
    }
    if(play_dev_handle != NULL)
    {
        esp_codec_dev_set_out_vol(play_dev_handle, volume);
    }
    else
    {
        ESP_LOGW(TAG, "play_dev_handle is NULL");
    }
}
