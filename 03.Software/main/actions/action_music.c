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
static TaskHandle_t task_handle = 0;
static void music_player_task(void *pvParameters);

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
    //timer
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

    if(xTaskCreate(music_player_task, "music_player_task", 4096, NULL, 10, &task_handle) != pdPASS)
    {
        ESP_LOGE(TAG, "Failed to create music player task");
    }
}

void action_music_unload_start(lv_event_t *e)
{
    if(timer != NULL)
    {
        lv_timer_del(timer);
        timer = NULL;
    }
    if(task_handle != 0)
    {
        vTaskDelete(task_handle);
        task_handle = 0;
    }
}

static void music_player_task(void *pvParameters)
{
    while(1)
    {
        vTaskDelay(1000 / portTICK_PERIOD_MS);
        ESP_LOGI(TAG, "Music player task");

    }
}