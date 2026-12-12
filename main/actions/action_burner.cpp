#include "actions.h"
#include "screens.h"

#include "elf.h"
#include "flasher.h"
#include "flm.h"
#include "hex.h"
#include "rts_link_task.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <new>
#include <string>
#include <sys/stat.h>
#include <vector>

const char *TAG = "burner";

 const char *base_path = MOUNT_POINT;
const char *directory = MOUNT_POINT"/firmware/";
const char *file_path = MOUNT_POINT"/firmware/readme.txt";
const char *cfg_file_path = MOUNT_POINT"/firmware/set_erase_chip";

static char flm_path[256];
static char firmware_path[256];
static uint16_t success_count = 0;
static bool erase_chip_requested = false;

static bool has_extension(const char *name, const char *extension)
{
    const size_t name_length = std::strlen(name);
    const size_t extension_length = std::strlen(extension);
    if(name_length < extension_length)
    {
        return false;
    }

    const char *suffix = name + name_length - extension_length;
    for(size_t i = 0; i < extension_length; ++i)
    {
        if(std::tolower(static_cast<unsigned char>(suffix[i])) !=
           std::tolower(static_cast<unsigned char>(extension[i])))
        {
            return false;
        }
    }
    return true;
}

static void find_burn_files(void)
{
    flm_path[0] = '\0';
    firmware_path[0] = '\0';

    DIR *dir = opendir(directory);
    if(dir == nullptr)
    {
        return;
    }

    dirent *entry;
    while((entry = readdir(dir)) != nullptr)
    {
        if(entry->d_name[0] == '\0')
        {
            continue;
        }

        char full_path[256];
        std::snprintf(full_path, sizeof(full_path), "%s%s", directory, entry->d_name);

        if(flm_path[0] == '\0' && has_extension(entry->d_name, ".flm"))
        {
            rtslink::FlmImage flm;
            if(flm.load(full_path))
            {
                std::snprintf(flm_path, sizeof(flm_path), "%s", full_path);
            }
        }
        else if(firmware_path[0] == '\0' &&
                (has_extension(entry->d_name, ".hex") ||
                 has_extension(entry->d_name, ".elf") ||
                 has_extension(entry->d_name, ".axf")))
        {
            if(has_extension(entry->d_name, ".hex"))
            {
                std::vector<rtslink::HexSegment> segments;
                if(rtslink::parse_hex(full_path, segments))
                {
                    std::snprintf(firmware_path, sizeof(firmware_path), "%s", full_path);
                }
            }
            else
            {
                std::snprintf(firmware_path, sizeof(firmware_path), "%s", full_path);
            }
        }
    }
    closedir(dir);
}

static void create_readme_txt(void)
{

    struct stat s = {0};

    bool directory_exists = stat(directory, &s) == 0;
    if(!directory_exists)
    {
        if(mkdir(directory, 0775) != 0)
        {
            ESP_LOGE(TAG, "mkdir %s failed", directory);
        }
    }

    // readme.txt 不存在创建一个
    if(stat(file_path, &s) != 0)
    {
        FILE *f = fopen(file_path, "w");
        if(f)
        {
            fprintf(f, "Copy *.FLM and *.Hex into THIS folder.\n");
            fprintf(f, "Note: Only supports one Hex file and one FLM file.\n");
            fprintf(f, "\n");
            fprintf(f, "SWCLK - GPIO%d\n", CONFIG_RTS_LINK_SWCLK_GPIO);
            fprintf(f, "SWDIO - GPIO%d\n", CONFIG_RTS_LINK_SWDIO_GPIO);
            fprintf(f, "RESET - GPIO%d\n", CONFIG_RTS_LINK_NRST_GPIO);
            fprintf(f, "set_erase_chip file exist - will erase the chip\n");
            fprintf(f, "\n");
            fclose(f);
        }
        else
        {
            ESP_LOGW(TAG, "create file failed: %s", file_path);
        }
    }
}

extern "C" void action_ui_burner_loaded(lv_event_t *e)
{
    bool is_hex_loaded_success = false;
    bool is_flm_loaded_success = false;
    struct stat s = {0};

    ESP_LOGW(TAG, "burner_loaded");

    create_readme_txt();
    find_burn_files();
    success_count = 0;
    erase_chip_requested = stat(cfg_file_path, &s) == 0;
    lv_label_set_text_fmt(objects.success_count, "%u", success_count);

    if(flm_path[0] != '\0')
    {
        is_flm_loaded_success = true;
        const char *name = std::strrchr(flm_path, '/');
        lv_label_set_text(objects.flm_file_name, name ? name + 1 : flm_path);
    }
    else
    {
        ESP_LOGW(TAG, "load FLM failed");
        lv_label_set_text(objects.flm_file_name, "Not Found");
    }

    if(firmware_path[0] != '\0')
    {
        is_hex_loaded_success = true;
        const char *name = std::strrchr(firmware_path, '/');
        lv_label_set_text(objects.hex_file_name, name ? name + 1 : firmware_path);
        if(has_extension(firmware_path, ".hex"))
        {
            std::vector<rtslink::HexSegment> segments;
            if(rtslink::parse_hex(firmware_path, segments))
            {
                lv_label_set_text_fmt(objects.hex_check_sum, "0x%08X",
                                      static_cast<unsigned>(rtslink::hex_checksum(segments)));
            }
            else
            {
                lv_label_set_text(objects.hex_check_sum, "N/A");
            }
        }
        else
        {
            lv_label_set_text(objects.hex_check_sum, "N/A");
        }
        lv_label_set_text(objects.hex_md5, "N/A");
    }
    else
    {
        ESP_LOGW(TAG, "load hex failed");
        lv_label_set_text(objects.hex_file_name, "Not Found");
        lv_label_set_text(objects.hex_check_sum, "N/A");
        lv_label_set_text(objects.hex_md5, "N/A");
    }

    if(is_hex_loaded_success && is_flm_loaded_success)
    {
        lv_label_set_text(objects.burner_status, "Ready");
        lv_obj_set_style_bg_color(objects.burner_status, lv_color_hex(0x00FF00), LV_PART_MAIN | LV_STATE_DEFAULT);
    }
    else
    {
        lv_label_set_text(objects.burner_status, "Not Ready");
        lv_obj_set_style_bg_color(objects.burner_status, lv_color_hex(0xFF0000), LV_PART_MAIN | LV_STATE_DEFAULT);
    }
}

extern "C" void action_ui_burner_unloaded(lv_event_t *e)
{
   
}

static bool test(void)
{
    find_burn_files();
    const char *flm = flm_path;
    const char *firmware = firmware_path;

    if(flm[0] == '\0')
    {
        ESP_LOGW(TAG, "flash: no usable FLM file found in %s", directory);
        return false;
    }
    if(firmware[0] == '\0')
    {
        ESP_LOGW(TAG, "flash: no usable firmware file found in %s", directory);
        return false;
    }

    rtslink::Flasher flasher(rtslink::rts_link_host());
    ESP_LOGI(TAG,"flash: flm=%s firmware=%s\n", flm, firmware);
    flasher.set_clock(5000000);
    if(!flasher.set_flm(flm))
    {
        ESP_LOGW(TAG,"flash: cannot use FLM (needs an existing .FLM file): %s\n", flm);
        return false;
    }
    if(!flasher.set_firmware(firmware))
    {
        ESP_LOGW(TAG,"flash: cannot use firmware (needs an existing .hex/.elf/.axf file): %s\n", firmware);
        return false;
    }

    const bool ok                     = flasher.start();
    const rtslink::FlasherState state = flasher.state();
    ESP_LOGI(TAG, "flash: %s, phase=%u, error=%u, progress=%u%%",
             ok ? "success" : "failed",
             static_cast<unsigned>(state.phase),
             static_cast<unsigned>(state.error),
             static_cast<unsigned>(state.progress));
    return ok;
}
extern "C" void action_ui_burner_btn_start(lv_event_t *e)
{
    ESP_LOGW(TAG, "flashing_start");
    if(flm_path[0] != '\0' && firmware_path[0] != '\0')
    {
        lv_label_set_text(objects.burner_status, "Working");
        lv_obj_set_style_bg_color(objects.burner_status, lv_color_hex(0x0000FF),
                                  LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_refr_now(nullptr);

        if(test())
        {
            lv_label_set_text(objects.burner_status, "Success");
            lv_obj_set_style_bg_color(objects.burner_status, lv_color_hex(0x00FF00),
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
            success_count += 1;
            lv_label_set_text_fmt(objects.success_count, "%u", success_count);
        }
        else
        {
            lv_label_set_text(objects.burner_status, "Failed");
            lv_obj_set_style_bg_color(objects.burner_status, lv_color_hex(0xFF0000),
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
        }
    }
}
