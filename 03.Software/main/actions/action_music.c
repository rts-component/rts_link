#include "actions.h"
#include "screens.h"
#include "eez-flow.h"
#include "vars.h"
#include "images.h"
#include "esp_log.h"
#include <dirent.h>
#include "string.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver_audio_play.h"
#include "audio_player.h"
#include "driver_pca9557.h"

static const char *TAG = "action_music";

const lv_img_dsc_t *bk_img[] =
    {
        &img_jay_chou0_320x240,
        &img_jay_chou1_320x240,
        &img_jay_chou2_320x240,
        &img_jay_chou3_320x240,
        &img_jay_chou4_320x240,
};

static lv_timer_t *timer = NULL;
static void _audio_player_callback(audio_player_cb_ctx_t *ctx);

static void action_music_timer_cb(lv_timer_t *t)
{
    static int i = 0;
    if(objects.music_bk_img) lv_img_set_src(objects.music_bk_img, bk_img[i]);
    i++;
    if(i >= 5)
    {
        i = 0;
    }
}

void action_music_loaded(lv_event_t *e)
{
    // timer
    timer = lv_timer_create(action_music_timer_cb, 5000, NULL);

    DIR *dir = opendir("/data/music/");
    if(dir == NULL)
    {
        ESP_LOGE(TAG, "Failed to open directory");
        return;
    }

    lv_dropdown_clear_options(objects.music_dropdown);
    while(1)
    {
        struct dirent *entry = readdir(dir);
        if(entry == NULL)
        {
            break;
        }
        if(entry->d_type == DT_REG)
        {
            if(strstr(entry->d_name, ".mp3") || strstr(entry->d_name, ".wav"))
            {
                ESP_LOGI(TAG, "Music file %s", entry->d_name);
                lv_dropdown_add_option(objects.music_dropdown, entry->d_name, LV_DROPDOWN_POS_LAST);
            }
        }
    }
    closedir(dir);
    driver_audio_init(_audio_player_callback);
    char filename[128];
    char path[128];
    lv_dropdown_get_selected_str(objects.music_dropdown, filename, sizeof(filename));

    lv_snprintf(path, sizeof(path), "/data/music/%s", filename);

    // const char *filename = "/data/music/Canon.mp3";
    FILE *fp = fopen(path, "rb");
    if(fp)
    {
        ESP_LOGI(TAG, "Playing '%s'", path);
        audio_player_play(fp);
    }
    else
    {
        ESP_LOGE(TAG, "unable to open filename '%s'", path);
    }
}

void action_music_unload_start(lv_event_t *e)
{
    if(timer != NULL)
    {
        lv_timer_del(timer);
        timer = NULL;
    }
    driver_audio_deinit();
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