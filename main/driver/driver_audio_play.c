#include "driver_audio_play.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "driver/i2s_std.h"
#include "audio_player.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_check.h"
#include "driver_iic.h"
#include "driver_pca9557.h"

// 音频
#define VOLUME_DEFAULT            60

#define CODEC_DEFAULT_SAMPLE_RATE (48000)
#define CODEC_DEFAULT_BIT_WIDTH   (16)
#define CODEC_DEFAULT_ADC_VOLUME  (24.0)
#define CODEC_DEFAULT_CHANNEL     (2)

#define BSP_I2S_NUM               I2S_NUM_1

#define GPIO_I2S_LRCK             (GPIO_NUM_13)
#define GPIO_I2S_MCLK             (GPIO_NUM_38)
#define GPIO_I2S_SCLK             (GPIO_NUM_14)
#define GPIO_I2S_SDIN             (GPIO_NUM_12)
#define GPIO_I2S_DOUT             (GPIO_NUM_45)
#define GPIO_PWR_CTRL             (GPIO_NUM_NC)

static esp_codec_dev_handle_t play_dev_handle;
static esp_codec_dev_handle_t record_dev_handle;

static i2s_chan_handle_t i2s_tx_chan = NULL;
static i2s_chan_handle_t i2s_rx_chan = NULL;
static const audio_codec_data_if_t *i2s_data_if = NULL;

static const char *TAG = "driver_audio_play";

static esp_err_t _audio_player_std_clock(uint32_t rate, uint32_t bits_cfg, i2s_slot_mode_t ch);

static esp_err_t I2S_init(void)
{
    esp_err_t ret = ESP_FAIL;
    if(i2s_tx_chan && i2s_rx_chan)
    {
        /* Audio was initialized before */
        return ESP_OK;
    }

    /* Setup I2S peripheral */
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(BSP_I2S_NUM, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true; // Auto clear the legacy data in the DMA buffer
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &i2s_tx_chan, &i2s_rx_chan));

    /* Setup I2S channels */
    const i2s_std_config_t std_cfg_default = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),                              // 采样率16000
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(32, I2S_SLOT_MODE_STEREO), // 32位 2通道
        .gpio_cfg = {
            .mclk = GPIO_I2S_MCLK,
            .bclk = GPIO_I2S_SCLK,
            .ws = GPIO_I2S_LRCK,
            .dout = GPIO_I2S_DOUT,
            .din = GPIO_I2S_SDIN,
        },
    };

    if(i2s_tx_chan != NULL)
    {
        ESP_GOTO_ON_ERROR(i2s_channel_init_std_mode(i2s_tx_chan, &std_cfg_default), err, TAG, "I2S channel initialization failed");
        ESP_GOTO_ON_ERROR(i2s_channel_enable(i2s_tx_chan), err, TAG, "I2S enabling failed");
    }
    if(i2s_rx_chan != NULL)
    {
        ESP_GOTO_ON_ERROR(i2s_channel_init_std_mode(i2s_rx_chan, &std_cfg_default), err, TAG, "I2S channel initialization failed");
        ESP_GOTO_ON_ERROR(i2s_channel_enable(i2s_rx_chan), err, TAG, "I2S enabling failed");
    }

    audio_codec_i2s_cfg_t i2s_cfg = {
        .port = BSP_I2S_NUM,
        .rx_handle = i2s_rx_chan,
        .tx_handle = i2s_tx_chan,
    };
    i2s_data_if = audio_codec_new_i2s_data(&i2s_cfg);
    if(i2s_data_if == NULL)
    {
        goto err;
    }

    return ESP_OK;

err:
    if(i2s_tx_chan)
    {
        i2s_del_channel(i2s_tx_chan);
    }
    if(i2s_rx_chan)
    {
        i2s_del_channel(i2s_rx_chan);
    }

    return ret;
}

static esp_codec_dev_handle_t es8311_init(void)
{
    if(i2s_data_if == NULL)
    {
        /* Configure I2S peripheral and Power Amplifier */
        ESP_ERROR_CHECK(I2S_init());
    }
    assert(i2s_data_if);

    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();

    audio_codec_i2c_cfg_t i2c_cfg = {
        .port = BSP_I2C_NUM,
        .addr = ES8311_CODEC_DEFAULT_ADDR,
        .bus_handle = driver_iic_get_bus(),
        .clock_speed_hz = BSP_I2C_FREQ_HZ,
    };
    const audio_codec_ctrl_if_t *i2c_ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    assert(i2c_ctrl_if);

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
    const audio_codec_if_t *es8311_dev = es8311_codec_new(&es8311_cfg);
    assert(es8311_dev);

    esp_codec_dev_cfg_t codec_dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = es8311_dev,
        .data_if = i2s_data_if,
    };
    return esp_codec_dev_new(&codec_dev_cfg);
}

static esp_err_t _audio_player_mute_fn(AUDIO_PLAYER_MUTE_SETTING setting)
{
    esp_err_t ret = ESP_OK;
    int volume = 0;
    // 获取当前音量
    esp_codec_dev_get_out_vol(play_dev_handle, &volume);
    // 判断是否需要静音
    esp_codec_dev_set_out_mute(play_dev_handle, setting == AUDIO_PLAYER_MUTE ? true : false);
    // 如果不是静音 设置音量
    if(setting == AUDIO_PLAYER_UNMUTE)
    {
        esp_codec_dev_set_out_vol(play_dev_handle, volume);
    }
    ret = ESP_OK;

    return ret;
}

// 播放音乐函数 播放音乐的时候 会不断进入
static esp_err_t _audio_player_write_fn(const void *audio_buffer, size_t len, size_t *bytes_written, uint32_t timeout_ms)
{
    esp_err_t ret = ESP_OK;
    ret = esp_codec_dev_write(play_dev_handle, (void *)audio_buffer, len);
    *bytes_written = len;

    return ret;
}

// 设置采样率 播放的时候进入一次
static esp_err_t _audio_player_std_clock(uint32_t rate, uint32_t bits_cfg, i2s_slot_mode_t ch)
{
    esp_err_t ret = ESP_OK;

    esp_codec_dev_sample_info_t fs = {
        .sample_rate = rate,
        .channel = ch,
        .bits_per_sample = bits_cfg,
    };

    if(play_dev_handle)
    {
        ret = esp_codec_dev_close(play_dev_handle);
        ret |= esp_codec_dev_open(play_dev_handle, &fs);
    }

    return ret;
}

static void _audio_player_callback(audio_player_cb_ctx_t *ctx)
{
    ESP_LOGI(TAG, "ctx->audio_event = %d", ctx->audio_event);
    switch(ctx->audio_event)
    {
    case AUDIO_PLAYER_CALLBACK_EVENT_IDLE:
    { // 播放完一首歌 进入这个case
        ESP_LOGI(TAG, "AUDIO_PLAYER_REQUEST_IDLE");
        break;
    }
    case AUDIO_PLAYER_CALLBACK_EVENT_PLAYING: // 正在播放音乐
        ESP_LOGI(TAG, "AUDIO_PLAYER_REQUEST_PLAY");
        pca9557_set_output_state(PA_EN_GPIO, 1); // 打开音频功放
        break;
    case AUDIO_PLAYER_CALLBACK_EVENT_PAUSE: // 正在暂停音乐
        ESP_LOGI(TAG, "AUDIO_PLAYER_REQUEST_PAUSE");
        pca9557_set_output_state(PA_EN_GPIO, 1); // 关闭音频功放
        break;
    default:
        break;
    }
}

void driver_audio_init(audio_player_cb_t call_back)
{
    static audio_player_config_t player_config = {0};
    
    play_dev_handle = es8311_init();
    assert((play_dev_handle) && "play_dev_handle not initialized");

    _audio_player_std_clock(CODEC_DEFAULT_SAMPLE_RATE, CODEC_DEFAULT_BIT_WIDTH, CODEC_DEFAULT_CHANNEL);
    esp_codec_dev_set_out_vol(play_dev_handle, 50);
    // 初始化音频播放
    player_config.mute_fn = _audio_player_mute_fn;
    player_config.write_fn = _audio_player_write_fn;
    player_config.clk_set_fn = _audio_player_std_clock;
    player_config.priority = 20;
    player_config.coreID = 0;

    ESP_ERROR_CHECK(audio_player_new(player_config));
    ESP_ERROR_CHECK(audio_player_callback_register(call_back, NULL));
}

void driver_audio_deinit(void)
{
    audio_player_delete();

    if(play_dev_handle)
    {
        esp_codec_dev_close(play_dev_handle);
        esp_codec_dev_delete(play_dev_handle);
        play_dev_handle = NULL;
    }
    if(i2s_tx_chan)
    {
        i2s_channel_disable(i2s_tx_chan);
        i2s_del_channel(i2s_tx_chan);
        i2s_tx_chan = NULL;
    }
    if(i2s_rx_chan)
    {
        i2s_channel_disable(i2s_rx_chan);
        i2s_del_channel(i2s_rx_chan);
        i2s_rx_chan = NULL;
    }
    if(i2s_data_if)
    {
        free((void *)i2s_data_if);
        i2s_data_if = NULL;
    }
}

void driver_audio_set_volume(uint8_t volume)
{
    if(play_dev_handle)
    {
        esp_codec_dev_set_out_vol(play_dev_handle, volume);
    }
    else
    {
        ESP_LOGE(TAG, "play_dev_handle is NULL");
    }
}