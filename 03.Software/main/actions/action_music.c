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
#include "esp_lvgl_port.h"

static const char *TAG = "action_music";

const lv_img_dsc_t *bk_img[] =
    {
        &img_jay_chou0_320x240,
        &img_jay_chou1_320x240,
        &img_jay_chou2_320x240,
        &img_jay_chou3_320x240,
        &img_jay_chou4_320x240,
};

typedef enum
{
    IDEL = 0,
    PLAYING,
    PAUSE,
    STOP,
} play_state_t;
static play_state_t play_state = IDEL;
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
    lv_label_set_text(objects.music_close_text, LV_SYMBOL_CLOSE);
    lv_label_set_text(objects.music_pre_text, LV_SYMBOL_PREV);
    lv_label_set_text(objects.music_play_pause_text, LV_SYMBOL_PLAY);
    lv_label_set_text(objects.music_next_text, LV_SYMBOL_NEXT);
    lv_label_set_text(objects.music_list_text, LV_SYMBOL_LIST);
    lv_label_set_text(objects.music_vol_text, LV_SYMBOL_VOLUME_MAX);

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

static void play_index(uint32_t selected_index)
{
    char filename[128];
    char path[128];
    lv_dropdown_set_selected(objects.music_dropdown, selected_index);
    lv_dropdown_get_selected_str(objects.music_dropdown, filename, sizeof(filename));
    lv_snprintf(path, sizeof(path), "/data/music/%s", filename);
    ESP_LOGI(TAG, "Playing '%s'", path);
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

static void _audio_player_callback(audio_player_cb_ctx_t *ctx)
{
    ESP_LOGI(TAG, "ctx->audio_event = %d", ctx->audio_event);
    switch(ctx->audio_event)
    {
    case AUDIO_PLAYER_CALLBACK_EVENT_IDLE:
    { // 播放完一首歌 进入这个case
        ESP_LOGI(TAG, "AUDIO_PLAYER_REQUEST_IDLE");
        play_state = IDEL;
        lvgl_port_lock(0);
        action_music_button_next(NULL);
        lvgl_port_unlock();
        break;
    }
    case AUDIO_PLAYER_CALLBACK_EVENT_PLAYING: // 正在播放音乐
        ESP_LOGI(TAG, "AUDIO_PLAYER_REQUEST_PLAY");
        play_state = PLAYING;
        pca9557_set_output_state(PA_EN_GPIO, 1); // 打开音频功放
        break;
    case AUDIO_PLAYER_CALLBACK_EVENT_PAUSE: // 正在暂停音乐
        ESP_LOGI(TAG, "AUDIO_PLAYER_REQUEST_PAUSE");
        play_state = PAUSE;
        pca9557_set_output_state(PA_EN_GPIO, 1); // 关闭音频功放
        break;
    case AUDIO_PLAYER_CALLBACK_EVENT_SHUTDOWN:
        ESP_LOGI(TAG, "AUDIO_PLAYER_REQUEST_SHUTDOWN");
        play_state = STOP;
        pca9557_set_output_state(PA_EN_GPIO, 0); // 关闭音频功放
        break;
    default:
        break;
    }
}

void action_music_button_next(lv_event_t *e)
{
    uint32_t selected_index=0;
    ESP_LOGI(TAG, "action_music_button_next");

    selected_index = lv_dropdown_get_selected(objects.music_dropdown);
    if(selected_index < lv_dropdown_get_option_count(objects.music_dropdown) - 1)
    {
        selected_index++;
    }
    else
    {
        selected_index = 0;
    }
    play_index(selected_index);
}

void action_music_button_pre(lv_event_t *e)
{
    uint32_t selected_index=0;
    ESP_LOGI(TAG, "action_music_button_pre");

    selected_index = lv_dropdown_get_selected(objects.music_dropdown);
    if(selected_index > 0)
    {
        selected_index--;
    }
    else
    {
        selected_index = lv_dropdown_get_option_count(objects.music_dropdown) - 1;
    }
    play_index(selected_index);
}

void action_music_button_pause(lv_event_t *e)
{
    ESP_LOGI(TAG, "action_music_button_pause");
    if (play_state == PLAYING)
    {
        lv_label_set_text(objects.music_play_pause_text, LV_SYMBOL_PLAY);
        audio_player_pause();
    }
    else if (play_state == PAUSE)
    {
        lv_label_set_text(objects.music_play_pause_text, LV_SYMBOL_PAUSE);
        audio_player_resume();
    }
    else
    {
        lv_label_set_text(objects.music_play_pause_text, LV_SYMBOL_PAUSE);
        action_music_button_next(NULL);
    }
}

void action_music_vol_changed(lv_event_t *e)
{
    lv_event_code_t event = lv_event_get_code(e);
    if (event == LV_EVENT_VALUE_CHANGED)
    {
        int volume = lv_slider_get_value(objects.music_vol);
        ESP_LOGI(TAG, "action_music_vol_changed %d", volume);
        driver_audio_set_volume(volume);
        if(volume == 0)lv_label_set_text(objects.music_vol_text, LV_SYMBOL_MUTE);
        else if(volume <= 50)lv_label_set_text(objects.music_vol_text, LV_SYMBOL_VOLUME_MID);
        else lv_label_set_text(objects.music_vol_text, LV_SYMBOL_VOLUME_MAX);
    }
}

void action_music_list_changed(lv_event_t *e)
{
    lv_event_code_t event = lv_event_get_code(e);
    if (event == LV_EVENT_VALUE_CHANGED)
    {
        ESP_LOGI(TAG, "action_music_list_changed %ld", lv_dropdown_get_selected(objects.music_dropdown));
        play_index(lv_dropdown_get_selected(objects.music_dropdown));
    }
}