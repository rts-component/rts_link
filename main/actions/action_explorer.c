#include "actions.h"
#include "lvgl.h"
#include "esp_log.h"
#include "eez-flow.h"
#include "screens.h"

#include <stdlib.h>
#include <string.h>

static const char *TAG = "file_explorer";

#if LV_USE_FILE_EXPLORER && (LV_USE_FS_STDIO || LV_USE_FS_POSIX || LV_USE_FS_WIN32 || LV_USE_FS_FATFS)

static const char *kExplorerRoot = "A:/sdcard";

static void file_explorer_return_to_main(void *user_data)
{
    (void)user_data;
    if(objects.explorer != NULL)
    {
        eez_flow_set_screen(SCREEN_ID_MAIN, LV_SCR_LOAD_ANIM_NONE, 0, 0);
    }
}

static void file_explorer_event_handler(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if(code != LV_EVENT_VALUE_CHANGED) return;

    lv_obj_t *obj = lv_event_get_target(e);
    const char *cur_path = lv_file_explorer_get_current_path(obj);
    const char *sel_fn = lv_file_explorer_get_selected_file_name(obj);
    if(sel_fn)
    {
        ESP_LOGI(TAG, "%s%s", cur_path, sel_fn);
    }
}

// Runs before the file explorer's own table handler. The VFS root (A:/) is not
// browsable here, so the opened /sdcard directory is the explorer's root; leave
// the explorer screen when Back is pressed there.
static bool file_explorer_is_root(const char *path)
{
    return path && (strcmp(path, "A:/") == 0 || strcmp(path, "A:") == 0 ||
                    strcmp(path, kExplorerRoot) == 0 ||
                    strcmp(path, "A:/sdcard/") == 0);
}

static void file_explorer_table_event_handler(lv_event_t *e)
{
    if(lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;

    lv_obj_t *table = lv_event_get_target(e);
    lv_obj_t *explorer = (lv_obj_t *)lv_event_get_user_data(e);
    uint32_t row = 0;
    uint32_t col = 0;
    lv_table_get_selected_cell(table, &row, &col);

    if(row == 0 && file_explorer_is_root(lv_file_explorer_get_current_path(explorer)))
    {
        lv_async_call(file_explorer_return_to_main, NULL);
    }
}

static void file_explorer_show(const char *path)
{
    lv_obj_t *file_explorer = lv_file_explorer_create(lv_screen_active());
    lv_file_explorer_set_sort(file_explorer, LV_EXPLORER_SORT_KIND);
    lv_file_explorer_open_dir(file_explorer, path);
    lv_obj_add_event_cb(file_explorer, file_explorer_event_handler, LV_EVENT_ALL, NULL);

    lv_obj_t *table = lv_file_explorer_get_file_table(file_explorer);
    lv_obj_add_event_cb(table, file_explorer_table_event_handler,
                        LV_EVENT_VALUE_CHANGED | LV_EVENT_PREPROCESS, file_explorer);
}

#endif

void action_explorer_loaded(lv_event_t *e)
{
    (void)e;
#if LV_USE_FILE_EXPLORER && (LV_USE_FS_STDIO || LV_USE_FS_POSIX || LV_USE_FS_WIN32 || LV_USE_FS_FATFS)
    file_explorer_show(kExplorerRoot);
#else
    ESP_LOGW(TAG, "LVGL file explorer is not enabled");
#endif
}