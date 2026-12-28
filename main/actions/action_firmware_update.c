#include "action_firmware_update.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_system.h"
#include "eez-flow.h"
#include "firmware_update.h"
#include "fonts.h"
#include "images.h"
#include "screens.h"
#include "wifi_station.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "action_firmware_update";

typedef enum {
    UPDATE_TASK_CHECK,
    UPDATE_TASK_INSTALL,
} update_task_mode_t;

typedef struct {
    update_task_mode_t mode;
    firmware_release_t release;
} update_task_args_t;

static lv_obj_t *s_main_entry;
static lv_obj_t *s_page;
static lv_obj_t *s_current_version_label;
static lv_obj_t *s_latest_version_label;
static lv_obj_t *s_status_label;
static lv_obj_t *s_progress_bar;
static lv_obj_t *s_check_button;
static lv_obj_t *s_install_button;
static lv_obj_t *s_back_button;
static firmware_release_t s_release;
static bool s_has_release;
static atomic_bool s_task_active = ATOMIC_VAR_INIT(false);

static const char *normalized_version(const char *version)
{
    return version[0] == 'v' ? version + 1 : version;
}

static void set_button_text(lv_obj_t *button, const char *text)
{
    lv_obj_t *label = lv_obj_get_child(button, 0);
    if (label != NULL) {
        lv_label_set_text(label, text);
    }
}

static void set_status(const char *text)
{
    if (lvgl_port_lock(0)) {
        if (s_status_label != NULL) {
            lv_label_set_text(s_status_label, text);
        }
        lvgl_port_unlock();
    } else {
        ESP_LOGE(TAG, "cannot acquire LVGL lock to update status");
    }
}

static void set_check_finished(const firmware_release_t *release, esp_err_t err)
{
    if (!lvgl_port_lock(0)) {
        atomic_store(&s_task_active, false);
        ESP_LOGE(TAG, "cannot acquire LVGL lock to show release result");
        return;
    }

    lv_obj_clear_state(s_check_button, LV_STATE_DISABLED);
    if (err == ESP_OK && release != NULL) {
        s_release = *release;
        s_has_release = true;
        const esp_app_desc_t *app = esp_app_get_description();
        const char *current_version = normalized_version(app->version);
        const char *latest_version = normalized_version(release->version);
        lv_label_set_text_fmt(s_latest_version_label, "Latest version: v%s", latest_version);
        if (strcmp(current_version, latest_version) == 0) {
            lv_label_set_text(s_status_label, "Same version; reinstall to test.");
            set_button_text(s_install_button, "Reinstall");
        } else {
            lv_label_set_text(s_status_label, "New firmware found. Tap Install.");
            set_button_text(s_install_button, "Install");
        }
        lv_obj_clear_flag(s_install_button, LV_OBJ_FLAG_HIDDEN);
    } else {
        s_has_release = false;
        lv_label_set_text(s_status_label, "Check failed. Verify Wi-Fi and retry.");
        ESP_LOGE(TAG, "firmware check failed: %s", esp_err_to_name(err));
    }
    atomic_store(&s_task_active, false);
    lvgl_port_unlock();
}

static void update_progress(int bytes_read, int image_size, void *context)
{
    (void)context;
    if (!lvgl_port_lock(0)) {
        ESP_LOGE(TAG, "cannot acquire LVGL lock to update progress");
        return;
    }

    if (bytes_read >= 0 && image_size > 0) {
        int percent = (int)(((int64_t)bytes_read * 100) / image_size);
        if (percent > 100) {
            percent = 100;
        }
        lv_bar_set_value(s_progress_bar, percent, LV_ANIM_OFF);
        lv_label_set_text_fmt(s_status_label, "Downloading: %d%%", percent);
    } else if (bytes_read >= 0) {
        lv_label_set_text_fmt(s_status_label, "Downloaded: %d KB",
                              bytes_read / 1024);
    }
    lvgl_port_unlock();
}

static void update_task(void *argument)
{
    update_task_args_t args = *(update_task_args_t *)argument;
    free(argument);

    if (args.mode == UPDATE_TASK_CHECK) {
        firmware_release_t release = {0};
        esp_err_t err = firmware_update_fetch_latest(&release);
        set_check_finished(&release, err);
        vTaskDelete(NULL);
        return;
    }

    set_status("Connecting and validating firmware...");
    esp_err_t err = firmware_update_install(&args.release, update_progress, NULL);
    if (err != ESP_OK) {
        if (lvgl_port_lock(0)) {
            atomic_store(&s_task_active, false);
            lv_obj_clear_state(s_check_button, LV_STATE_DISABLED);
            lv_obj_clear_state(s_install_button, LV_STATE_DISABLED);
            lv_obj_clear_state(s_back_button, LV_STATE_DISABLED);
            lv_label_set_text_fmt(s_status_label, "Update failed: %s", esp_err_to_name(err));
            lvgl_port_unlock();
        } else {
            atomic_store(&s_task_active, false);
            ESP_LOGE(TAG, "cannot acquire LVGL lock to report OTA failure");
        }
        vTaskDelete(NULL);
        return;
    }

    if (lvgl_port_lock(0)) {
        lv_bar_set_value(s_progress_bar, 100, LV_ANIM_OFF);
        lv_label_set_text(s_status_label, "Update complete. Restarting...");
        lvgl_port_unlock();
    } else {
        ESP_LOGE(TAG, "cannot acquire LVGL lock before OTA reboot");
    }
    vTaskDelay(pdMS_TO_TICKS(700));
    esp_restart();
}

static void start_update_task(update_task_mode_t mode)
{
    if (atomic_load(&s_task_active)) {
        return;
    }
    if (!wifi_station_is_connected()) {
        lv_label_set_text(s_status_label, "No Wi-Fi. Configure Wi-Fi first.");
        return;
    }
    if (mode == UPDATE_TASK_INSTALL && !s_has_release) {
        lv_label_set_text(s_status_label, "Check for an update first.");
        return;
    }

    update_task_args_t *args = calloc(1, sizeof(*args));
    if (args == NULL) {
        lv_label_set_text(s_status_label, "Not enough memory to start.");
        return;
    }
    args->mode = mode;
    if (mode == UPDATE_TASK_INSTALL) {
        args->release = s_release;
    }

    atomic_store(&s_task_active, true);
    lv_obj_add_state(s_check_button, LV_STATE_DISABLED);
    if (mode == UPDATE_TASK_INSTALL) {
        lv_obj_add_state(s_install_button, LV_STATE_DISABLED);
        lv_obj_add_state(s_back_button, LV_STATE_DISABLED);
        lv_bar_set_value(s_progress_bar, 0, LV_ANIM_OFF);
    } else {
        lv_obj_add_flag(s_install_button, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_latest_version_label, "Latest version: Checking...");
        lv_label_set_text(s_status_label, "Checking GitHub Releases...");
    }

    if (xTaskCreate(update_task, "fw_update", 8192, args, 5, NULL) != pdPASS) {
        free(args);
        atomic_store(&s_task_active, false);
        lv_obj_clear_state(s_check_button, LV_STATE_DISABLED);
        lv_obj_clear_state(s_install_button, LV_STATE_DISABLED);
        lv_obj_clear_state(s_back_button, LV_STATE_DISABLED);
        lv_label_set_text(s_status_label, "Could not start update task.");
        ESP_LOGE(TAG, "cannot create firmware update task");
    }
}

static lv_obj_t *create_button(lv_obj_t *parent, const char *text, int x, int y,
                               int width, int height, lv_event_cb_t callback)
{
    lv_obj_t *button = lv_btn_create(parent);
    lv_obj_set_pos(button, x, y);
    lv_obj_set_size(button, width, height);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x356AC3), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);

    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &ui_font_msyh14, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(label);
    return button;
}

static void check_button_clicked(lv_event_t *event)
{
    (void)event;
    start_update_task(UPDATE_TASK_CHECK);
}

static void install_button_clicked(lv_event_t *event)
{
    (void)event;
    start_update_task(UPDATE_TASK_INSTALL);
}

static void main_entry_deleted(lv_event_t *event)
{
    if (lv_event_get_target(event) == s_main_entry) {
        s_main_entry = NULL;
    }
}

static void back_button_clicked(lv_event_t *event)
{
    (void)event;
    eez_flow_set_screen(SCREEN_ID_MAIN, LV_SCR_LOAD_ANIM_NONE, 0, 0);
}

static void create_update_page(void)
{
    if (s_page != NULL) {
        return;
    }

    s_page = lv_obj_create(NULL);
    lv_obj_set_size(s_page, 320, 240);
    lv_obj_set_style_bg_color(s_page, lv_color_hex(0xF5F5F5), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_page, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_page, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_page, 0, LV_PART_MAIN);
    lv_obj_clear_flag(s_page, LV_OBJ_FLAG_SCROLLABLE);

    s_back_button = create_button(s_page, "Back", 8, 8, 56, 32, back_button_clicked);
    lv_obj_t *title = lv_label_create(s_page);
    lv_label_set_text(title, "Firmware Update");
    lv_obj_set_style_text_font(title, &ui_font_msyh14, LV_PART_MAIN);
    lv_obj_set_style_text_color(title, lv_color_hex(0x202020), LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 15);

    const esp_app_desc_t *app = esp_app_get_description();
    char current_version[64];
    snprintf(current_version, sizeof(current_version), "Current version: v%s",
             normalized_version(app->version));
    s_current_version_label = lv_label_create(s_page);
    lv_label_set_text(s_current_version_label, current_version);
    lv_obj_set_style_text_font(s_current_version_label, &ui_font_msyh14, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_current_version_label, lv_color_hex(0x202020), LV_PART_MAIN);
    lv_obj_align(s_current_version_label, LV_ALIGN_TOP_MID, 0, 55);

    s_latest_version_label = lv_label_create(s_page);
    lv_label_set_text(s_latest_version_label, "Latest version: Not checked");
    lv_obj_set_style_text_font(s_latest_version_label, &ui_font_msyh14, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_latest_version_label, lv_color_hex(0x202020), LV_PART_MAIN);
    lv_obj_align(s_latest_version_label, LV_ALIGN_TOP_MID, 0, 79);

    s_status_label = lv_label_create(s_page);
    lv_label_set_text(s_status_label, "Tap Check Updates to query GitHub.");
    lv_obj_set_width(s_status_label, 300);
    lv_label_set_long_mode(s_status_label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_status_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_status_label, &ui_font_msyh14, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_status_label, lv_color_hex(0x202020), LV_PART_MAIN);
    lv_obj_align(s_status_label, LV_ALIGN_TOP_MID, 0, 107);

    s_progress_bar = lv_bar_create(s_page);
    lv_obj_set_size(s_progress_bar, 270, 14);
    lv_obj_align(s_progress_bar, LV_ALIGN_TOP_MID, 0, 139);
    lv_bar_set_range(s_progress_bar, 0, 100);
    lv_bar_set_value(s_progress_bar, 0, LV_ANIM_OFF);

    s_check_button = create_button(s_page, "Check Updates", 30, 177, 120, 42,
                                   check_button_clicked);
    s_install_button = create_button(s_page, "Install", 170, 177, 120, 42,
                                     install_button_clicked);
    lv_obj_add_flag(s_install_button, LV_OBJ_FLAG_HIDDEN);
}

static void entry_clicked(lv_event_t *event)
{
    (void)event;
    create_update_page();
    lv_screen_load(s_page);
    start_update_task(UPDATE_TASK_CHECK);
}

void firmware_update_add_main_entry(lv_obj_t *main_screen)
{
    if (main_screen == NULL || s_main_entry != NULL) {
        return;
    }

    s_main_entry = lv_obj_create(main_screen);
    lv_obj_add_event_cb(s_main_entry, main_entry_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_set_size(s_main_entry, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(s_main_entry, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_main_entry, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_main_entry, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_main_entry, 0, LV_PART_MAIN);
    lv_obj_set_style_layout(s_main_entry, LV_LAYOUT_FLEX, LV_PART_MAIN);
    lv_obj_set_style_flex_flow(s_main_entry, LV_FLEX_FLOW_COLUMN, LV_PART_MAIN);
    lv_obj_set_style_flex_main_place(s_main_entry, LV_FLEX_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_flex_cross_place(s_main_entry, LV_FLEX_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_main_entry, 0, LV_PART_MAIN);
    lv_obj_add_flag(s_main_entry, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_main_entry, entry_clicked, LV_EVENT_CLICKED, NULL);

    lv_obj_t *icon = lv_image_create(s_main_entry);
    lv_image_set_src(icon, &img_info_64x64);
    lv_obj_t *label = lv_label_create(s_main_entry);
    lv_label_set_text(label, "Firmware");
    lv_obj_set_style_text_font(label, &ui_font_msyh14, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(0x000000), LV_PART_MAIN);
}
