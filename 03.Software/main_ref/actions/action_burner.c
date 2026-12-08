//#include "ui.h"
#include "esp_log.h"
#include "esp_check.h"
//#include "program_tool.h"
#include "screens.h"
#include "sdkconfig.h"

static const char *TAG = __FILENAME__;
//static prog_tool_api_t *prog = NULL;
static uint16_t success_count = 0;

// #include "esp_vfs.h"
// #include "esp_vfs_fat.h"
// #include "sdkconfig.h"
// #include "driver_sdcard.h"

const char *base_path = MOUNT_POINT;
const char *directory = MOUNT_POINT"/firmware/";
const char *file_path = MOUNT_POINT"/firmware/readme.txt";
const char *cfg_file_path = MOUNT_POINT"/firmware/set_erase_chip";

static void create_readme_txt(void)
{

    // struct stat s = {0};

    // bool directory_exists = stat(directory, &s) == 0;
    // if(!directory_exists)
    // {
    //     if(mkdir(directory, 0775) != 0)
    //     {
    //         ESP_LOGE(TAG, "mkdir %s failed", directory);
    //     }
    // }

    // // readme.txt 不存在创建一个
    // if(stat(file_path, &s) != 0)
    // {
    //     FILE *f = fopen(file_path, "w");
    //     if(f)
    //     {
    //         fprintf(f, "Copy *.FLM and *.Hex into THIS folder.\n");
    //         fprintf(f, "Note: Only supports one Hex file and one FLM file.\n");
    //         fprintf(f, "\n");
    //         fprintf(f, "SWCLK - GPIO%d\n", CONFIG_ESP_SWD_CLK_PIN);
    //         fprintf(f, "SWDIO - GPIO%d\n", CONFIG_ESP_SWD_IO_PIN);
    //         fprintf(f, "RESET - GPIO%d\n", CONFIG_ESP_SWD_NRST_PIN);
    //         fprintf(f, "set_erase_chip file exist - will erase the chip\n");
    //         fprintf(f, "\n");
    //         fclose(f);
    //     }
    //     else
    //     {
    //         ESP_LOGW(TAG, "create file failed: %s", file_path);
    //     }
    // }
}

void action_ui_burner_loaded(lv_event_t *e)
{
    // bool is_hex_loaded_success = false;
    // bool is_flm_loaded_success = false;
    // struct stat s = {0};

    // ESP_LOGW(TAG, "burner_loaded");

    // create_readme_txt();

    // success_count = 0;
    // prog = program_tool_new(directory);
    // if(prog)
    // {
    //     if(PTE_OK == prog->find_and_load_hex_file(prog))
    //     {
    //         is_hex_loaded_success = true;
    //         lv_label_set_text(objects.hex_file_name, prog->get_hex_file_name(prog));
    //         lv_label_set_text_fmt(objects.hex_check_sum, "0x%04X", prog->get_hex_file_checksum(prog));
    //         lv_label_set_text_fmt(objects.hex_md5, "%s", prog->get_hex_md5(prog));
    //     }
    //     else
    //     {
    //         ESP_LOGW(TAG, "load hex failed");
    //         lv_label_set_text(objects.hex_file_name, "load hex failed");
    //     }

    //     if(PTE_OK == prog->find_and_load_flm_file(prog))
    //     {
    //         is_flm_loaded_success = true;
    //         lv_label_set_text(objects.flm_file_name, prog->get_flm_file_name(prog));
    //     }
    //     else
    //     {
    //         ESP_LOGW(TAG, "load FLM failed");
    //         lv_label_set_text(objects.flm_file_name, "load FLM failed");
    //     }

    //     if(0 == stat(cfg_file_path, &s))
    //     {
    //         prog->is_erase_chip = true;
    //     }
    // }

    // if(is_hex_loaded_success && is_flm_loaded_success)
    // {
    //     lv_label_set_text(objects.burner_status, "Ready");
    //     lv_obj_set_style_bg_color(objects.burner_status, lv_color_hex(0x00FF00), LV_PART_MAIN | LV_STATE_DEFAULT);
    // }
    // else
    // {
    //     lv_label_set_text(objects.burner_status, "Not Ready");
    //     lv_obj_set_style_bg_color(objects.burner_status, lv_color_hex(0xFF0000), LV_PART_MAIN | LV_STATE_DEFAULT);
    // }
}

void action_ui_burner_unloaded(lv_event_t *e)
{
    // // Your code here
    // ESP_LOGW(TAG, "burner_unloaded");
    // program_tool_delete(&prog);
    // ESP_LOGW(TAG, "%p", prog);

    // // esp_vfs_fat_spiflash_unmount_rw_wl(base_path, s_wl_handle);
    // // s_wl_handle = WL_INVALID_HANDLE;
}

void action_ui_burner_btn_start(lv_event_t *e)
{
    // // Your code here
    // ESP_LOGW(TAG, "flashing_start");
    // if(prog)
    // {
    //     lv_label_set_text(objects.burner_status, "Working");
    //     lv_obj_set_style_bg_color(objects.burner_status, lv_color_hex(0x0000FF), LV_PART_MAIN | LV_STATE_DEFAULT);
    //     lv_refr_now(NULL);
    //     if(PTE_OK == prog->start_download(prog))
    //     {
    //         lv_label_set_text(objects.burner_status, "Success");
    //         lv_obj_set_style_bg_color(objects.burner_status, lv_color_hex(0x00FF00), LV_PART_MAIN | LV_STATE_DEFAULT);

    //         success_count += 1;
    //         lv_label_set_text_fmt(objects.success_count, "%d", success_count);
    //     }
    //     else
    //     {
    //         lv_label_set_text(objects.burner_status, "Failed");
    //         lv_obj_set_style_bg_color(objects.burner_status, lv_color_hex(0xFF0000), LV_PART_MAIN | LV_STATE_DEFAULT);
    //     }
    // }
}