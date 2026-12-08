#include "actions.h"
#include "lvgl.h"
#include "esp_log.h"
#include "eez-flow.h"
#include "screens.h"

static const char *TAG = "file_explorer";

#if LV_USE_TABLE && LV_USE_FILE_EXPLORER && (LV_USE_FS_STDIO || LV_USE_FS_POSIX || LV_USE_FS_WIN32 || LV_USE_FS_FATFS)

#include <stdlib.h>
#include <string.h>

static void file_explorer_event_handler(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *obj = lv_event_get_target(e);

    if(code == LV_EVENT_VALUE_CHANGED)
    {
        const char *cur_path = lv_file_explorer_get_current_path(obj);
        const char *sel_fn = lv_file_explorer_get_selected_file_name(obj);
        ESP_LOGI(TAG, "%s%s", cur_path, sel_fn);
        if((lv_strcmp(sel_fn, "..") == 0) && (lv_strcmp(cur_path, "A:") == 0))
        {
            eez_flow_set_screen(SCREEN_ID_MAIN, LV_SCR_LOAD_ANIM_NONE, 0, 0);
        }
    }
}

void file_explorer_show(char *path)
{
    lv_obj_t *file_explorer = lv_file_explorer_create(lv_screen_active());
    lv_file_explorer_set_sort(file_explorer, LV_EXPLORER_SORT_KIND);

    lv_file_explorer_open_dir(file_explorer, path);

    lv_obj_add_event_cb(file_explorer, file_explorer_event_handler, LV_EVENT_ALL, NULL);
}

#endif

void action_explorer_loaded(lv_event_t *e)
{
    //file_explorer_show("A:/sdcard");
}