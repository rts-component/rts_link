#include "actions.h"
#include "screens.h"
#include "eez-flow.h"
#include "vars.h"
#include "images.h"
#include "esp_log.h"
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver_audio_play.h"
#include "audio_player.h"
#include "driver_pca9557.h"

static const char *TAG = "action_music";

static const lv_img_dsc_t *bk_img[] =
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

static volatile play_state_t play_state = IDEL;
static volatile bool play_next_pending = false;
static volatile bool music_active = false;
static bool audio_ready = false;
static lv_timer_t *timer = NULL;
static int bg_index = 0;
static uint32_t timer_ticks = 0;

static void _audio_player_callback(audio_player_cb_ctx_t *ctx);

static bool has_music_extension(const char *name)
{
    const char *dot = strrchr(name, '.');
    if(!dot) return false;
    return (strcasecmp(dot, ".mp3") == 0) || (strcasecmp(dot, ".wav") == 0);
}

static void update_volume_label(int volume)
{
    if(!objects.music_vol_text) return;
    if(volume == 0) lv_label_set_text(objects.music_vol_text, LV_SYMBOL_MUTE);
    else if(volume <= 50) lv_label_set_text(objects.music_vol_text, LV_SYMBOL_VOLUME_MID);
    else lv_label_set_text(objects.music_vol_text, LV_SYMBOL_VOLUME_MAX);
}

static void action_music_timer_cb(lv_timer_t *t)
{
    (void)t;
    if(!music_active) return;

    timer_ticks++;
    if(timer_ticks % 50 == 0)
    {
        if(objects.music_bk_img)
        {
            lv_image_set_src(objects.music_bk_img, bk_img[bg_index]);
        }
        bg_index = (bg_index + 1) % (int)(sizeof(bk_img) / sizeof(bk_img[0]));
    }

    if(play_next_pending)
    {
        play_next_pending = false;
        action_music_button_next(NULL);
    }
}

void action_music_loaded(lv_event_t *e)
{
    (void)e;
    if(!objects.music_dropdown || !objects.music_play_pause_text ||
       !objects.music_vol_text || !objects.music_vol)
    {
        return;
    }

    music_active = true;
    play_state = IDEL;
    play_next_pending = false;
    bg_index = 0;
    timer_ticks = 0;

    lv_label_set_text(objects.music_play_pause_text, LV_SYMBOL_PLAY);
    update_volume_label(lv_slider_get_value(objects.music_vol));
    if(objects.music_bk_img)
    {
        lv_image_set_src(objects.music_bk_img, bk_img[0]);
    }

    if(timer != NULL)
    {
        lv_timer_del(timer);
    }
    timer = lv_timer_create(action_music_timer_cb, 100, NULL);

    lv_dropdown_clear_options(objects.music_dropdown);

    DIR *dir = opendir(MOUNT_POINT "/music/");
    if(dir == NULL)
    {
        ESP_LOGE(TAG, "Failed to open directory %s/music/", MOUNT_POINT);
        return;
    }

    uint32_t music_count = 0;
    while(1)
    {
        struct dirent *entry = readdir(dir);
        if(entry == NULL)
        {
            break;
        }
        if(entry->d_name[0] == '\0') continue;
        if(!has_music_extension(entry->d_name)) continue;

        char path[300];
        int written = snprintf(path, sizeof(path), MOUNT_POINT "/music/%s", entry->d_name);
        if(written < 0 || (size_t)written >= sizeof(path)) continue;

        struct stat st;
        if(stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;

        ESP_LOGI(TAG, "Music file %s", entry->d_name);
        lv_dropdown_add_option(objects.music_dropdown, entry->d_name, LV_DROPDOWN_POS_LAST);
        music_count++;
    }
    closedir(dir);

    if(music_count == 0)
    {
        ESP_LOGW(TAG, "No music files found");
        return;
    }

    lv_dropdown_set_selected(objects.music_dropdown, 0);
    esp_err_t err = driver_audio_init(_audio_player_callback);
    if(err != ESP_OK)
    {
        ESP_LOGE(TAG, "audio init failed: %s", esp_err_to_name(err));
        return;
    }
    audio_ready = true;
    driver_audio_set_volume((uint8_t)lv_slider_get_value(objects.music_vol));
}

void action_music_unload_start(lv_event_t *e)
{
    (void)e;
    music_active = false;
    play_next_pending = false;

    if(timer != NULL)
    {
        lv_timer_del(timer);
        timer = NULL;
    }

    if(audio_ready)
    {
        driver_audio_deinit();
        audio_ready = false;
    }

    pca9557_set_output_state(PA_EN_GPIO, 0);
    play_state = STOP;
}

static void play_index(uint32_t selected_index)
{
    if(!music_active || !objects.music_dropdown) return;

    uint32_t option_count = lv_dropdown_get_option_count(objects.music_dropdown);
    if(option_count == 0)
    {
        ESP_LOGW(TAG, "No music options to play");
        return;
    }
    if(selected_index >= option_count)
    {
        selected_index = 0;
    }

    lv_dropdown_set_selected(objects.music_dropdown, selected_index);

    char filename[128];
    lv_dropdown_get_selected_str(objects.music_dropdown, filename, sizeof(filename));
    if(filename[0] == '\0') return;

    char path[256];
    int written = snprintf(path, sizeof(path), MOUNT_POINT "/music/%s", filename);
    if(written < 0 || (size_t)written >= sizeof(path))
    {
        ESP_LOGE(TAG, "Music path too long");
        return;
    }

    ESP_LOGI(TAG, "Playing '%s'", path);
    FILE *fp = fopen(path, "rb");
    if(!fp)
    {
        ESP_LOGE(TAG, "unable to open filename '%s'", path);
        return;
    }

    esp_err_t err = audio_player_play(fp);
    if(err != ESP_OK)
    {
        ESP_LOGE(TAG, "audio_player_play failed: %s", esp_err_to_name(err));
        fclose(fp);
        return;
    }

    if(objects.music_play_pause_text)
    {
        lv_label_set_text(objects.music_play_pause_text, LV_SYMBOL_PAUSE);
    }
}

static void _audio_player_callback(audio_player_cb_ctx_t *ctx)
{
    if(!ctx) return;
    ESP_LOGI(TAG, "ctx->audio_event = %d", ctx->audio_event);
    switch(ctx->audio_event)
    {
    case AUDIO_PLAYER_CALLBACK_EVENT_IDLE:
        ESP_LOGI(TAG, "AUDIO_PLAYER_REQUEST_IDLE");
        play_state = IDEL;
        pca9557_set_output_state(PA_EN_GPIO, 0);
        if(music_active)
        {
            play_next_pending = true;
        }
        break;
    case AUDIO_PLAYER_CALLBACK_EVENT_PLAYING:
        ESP_LOGI(TAG, "AUDIO_PLAYER_REQUEST_PLAY");
        play_state = PLAYING;
        pca9557_set_output_state(PA_EN_GPIO, 1);
        break;
    case AUDIO_PLAYER_CALLBACK_EVENT_PAUSE:
        ESP_LOGI(TAG, "AUDIO_PLAYER_REQUEST_PAUSE");
        play_state = PAUSE;
        pca9557_set_output_state(PA_EN_GPIO, 0);
        break;
    case AUDIO_PLAYER_CALLBACK_EVENT_SHUTDOWN:
        ESP_LOGI(TAG, "AUDIO_PLAYER_REQUEST_SHUTDOWN");
        play_state = STOP;
        pca9557_set_output_state(PA_EN_GPIO, 0);
        break;
    case AUDIO_PLAYER_CALLBACK_EVENT_UNKNOWN_FILE_TYPE:
        ESP_LOGE(TAG, "unknown audio file type");
        play_state = STOP;
        pca9557_set_output_state(PA_EN_GPIO, 0);
        break;
    default:
        break;
    }
}

void action_music_button_next(lv_event_t *e)
{
    (void)e;
    if(!music_active || !objects.music_dropdown) return;

    uint32_t option_count = lv_dropdown_get_option_count(objects.music_dropdown);
    if(option_count == 0) return;

    uint32_t selected_index = lv_dropdown_get_selected(objects.music_dropdown);
    if(selected_index + 1 < option_count)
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
    (void)e;
    if(!music_active || !objects.music_dropdown) return;

    uint32_t option_count = lv_dropdown_get_option_count(objects.music_dropdown);
    if(option_count == 0) return;

    uint32_t selected_index = lv_dropdown_get_selected(objects.music_dropdown);
    if(selected_index > 0)
    {
        selected_index--;
    }
    else
    {
        selected_index = option_count - 1;
    }
    play_index(selected_index);
}

void action_music_button_pause(lv_event_t *e)
{
    (void)e;
    if(!music_active || !objects.music_dropdown || !objects.music_play_pause_text) return;

    if(play_state == PLAYING)
    {
        if(audio_player_pause() == ESP_OK)
        {
            lv_label_set_text(objects.music_play_pause_text, LV_SYMBOL_PLAY);
        }
    }
    else if(play_state == PAUSE)
    {
        if(audio_player_resume() == ESP_OK)
        {
            lv_label_set_text(objects.music_play_pause_text, LV_SYMBOL_PAUSE);
        }
    }
    else
    {
        uint32_t selected_index = lv_dropdown_get_selected(objects.music_dropdown);
        play_index(selected_index);
    }
}

void action_music_vol_changed(lv_event_t *e)
{
    lv_event_code_t event = lv_event_get_code(e);
    if(event == LV_EVENT_VALUE_CHANGED)
    {
        if(!objects.music_vol) return;
        int volume = lv_slider_get_value(objects.music_vol);
        ESP_LOGI(TAG, "action_music_vol_changed %d", volume);
        if(volume < 0) volume = 0;
        if(volume > 100) volume = 100;
        if(audio_ready)
        {
            driver_audio_set_volume((uint8_t)volume);
        }
        update_volume_label(volume);
    }
}

void action_music_list_changed(lv_event_t *e)
{
    lv_event_code_t event = lv_event_get_code(e);
    if(event == LV_EVENT_VALUE_CHANGED)
    {
        if(!music_active || !objects.music_dropdown) return;
        uint32_t selected = lv_dropdown_get_selected(objects.music_dropdown);
        ESP_LOGI(TAG, "action_music_list_changed %lu", (unsigned long)selected);
        play_index(selected);
    }
}
