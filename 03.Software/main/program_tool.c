#include "program_tool.h"
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "stdlib.h"
#include "string.h"
#include "dirent.h"
#include "ihex.h"
#include "rts_elf.h"
#include "flash_blob.h"
#include "FlashOS.h"
#include "swd_host.h"
#include "swd_flash.h"
#include "esp_timer.h"
#include "rom/md5_hash.h"

static const char *TAG = "prog tool";
static char *firmware_dir = NULL;

typedef struct
{
    prog_tool_api_t api;
    // FLM
    elf_file_t *elf_file;
    char flm_file_name[256];
    struct FlashDevice flashDevice;
    program_target_t algo;
    bool is_flm_loaded;
    // Hex
    struct ihex_object *ihex;
    char hex_file_name[256];
    uint16_t hex_checksum;
    char md5_str[32 + 1];
    bool is_hex_loaded;

} prog_tool_t;

static prog_tool_err_t find_and_load_flm_file(void const *handle);
static char *get_flm_file_name(void const *handle);
static prog_tool_err_t find_and_load_hex_file(void const *handle);
static char *get_hex_file_name(void const *handle);
static uint16_t get_hex_file_checksum(void const *handle);
static char *get_hex_md5(void const *handle);
static prog_tool_err_t start_download(void const *handle);

static void safe_free(void **ptr)
{
    if(ptr && *ptr)
    {                // 检查指针是否有效
        free(*ptr);  // 释放内存
        *ptr = NULL; // 将指针设置为NULL
    }
}

prog_tool_api_t *program_tool_new(char const *firmware_dir_path)
{
    if(!firmware_dir_path)
    {
        ESP_LOGE(TAG, "firmware_dir_path is NULL");
        return NULL;
    }

    firmware_dir = malloc(strlen(firmware_dir_path) + 1);
    if(!firmware_dir)
    {
        ESP_LOGE(TAG, "Memory allocation failed for firmware_dir");
        return NULL;
    }
    snprintf(firmware_dir, strlen(firmware_dir_path) + 1, "%s", firmware_dir_path);

    prog_tool_t *pt = malloc(sizeof(prog_tool_t));
    if(!pt)
    {
        ESP_LOGE(TAG, "Memory allocation failed for prog_tool_t");
        safe_free((void **)&firmware_dir);
        return NULL;
    }

    memset(pt, 0, sizeof(prog_tool_t));
    pt->api.find_and_load_flm_file = find_and_load_flm_file;
    pt->api.get_flm_file_name = get_flm_file_name;
    pt->api.find_and_load_hex_file = find_and_load_hex_file;
    pt->api.get_hex_file_name = get_hex_file_name;
    pt->api.get_hex_file_checksum = get_hex_file_checksum;
    pt->api.get_hex_md5 = get_hex_md5;
    pt->api.start_download = start_download;

    return &pt->api;
}

void program_tool_delete(prog_tool_api_t **handle)
{
    if(!handle || !*handle)
        return;

    prog_tool_t *pt = (prog_tool_t *)*handle;

    if(pt->elf_file)
    {
        rts_elf_unload(&pt->elf_file);
        pt->elf_file = NULL;
    }

    if(pt->algo.algo_blob)
    {
        free(pt->algo.algo_blob);
        pt->algo.algo_blob = NULL;
    }

    if(pt->ihex)
    {
        ihex_delete(pt->ihex);
        pt->ihex = NULL;
    }

    safe_free((void **)&firmware_dir);
    safe_free((void **)handle);
}

static prog_tool_err_t _find__file(void const *handle, char const *dir_path, char *suffix, char *name_buf, uint16_t name_buf_size)
{
    DIR *dir = NULL;
    struct dirent *p_dirent = NULL;

    // 1. open dir
    dir = opendir(dir_path);
    if(!dir)
    {
        ESP_LOGE(TAG, "opendir %s failed", dir_path);
        return PTE_OPEN_DIR_FAIL;
    }
    // 2. find first match file
    while((p_dirent = readdir(dir)) != NULL)
    {
        ESP_LOGI(TAG, "d_name: %s", p_dirent->d_name);
        int len = strlen(p_dirent->d_name);
        if(strcmp(p_dirent->d_name + len - strlen(suffix), suffix) == 0)
        {
            snprintf(name_buf, name_buf_size, "%s", p_dirent->d_name);

            closedir(dir);
            return PTE_OK;
        }
    }

    closedir(dir);
    return PTE_FILE_NOT_EXIST;
}

static prog_tool_err_t find_and_load_flm_file(void const *handle)
{
    prog_tool_t *pt = NULL;
    prog_tool_err_t status = PTE_OK;
    char *flm_file_path = NULL;
    uint32_t ro_size = 0;
    uint32_t rw_zi_size = 0;
    uint32_t PrgCode_offset = 0;
    uint32_t ram_start_addr = 0x20000000;
    const uint32_t blob_header[] = {0xE00ABE00, 0x062D780D, 0x24084068, 0xD3000040, 0x1E644058, 0x1C49D1FA, 0x2A001E52, 0x4770D1F2};
    uint32_t header_size = 0x20;

    if(!handle)
    {
        ESP_LOGE(TAG, "handle is NULL");
        status = PTE_PARAM_ERR;
        goto error_exit;
    }
    pt = (prog_tool_t *)handle;
    if(pt->elf_file)
    {
        ESP_LOGW(TAG, "FLM was loaded");
        status = PTE_OK;
        goto error_exit;
    }

    // find flm file
    status = _find__file(handle, firmware_dir, ".FLM", pt->flm_file_name, sizeof(pt->flm_file_name));
    if(status != PTE_OK)
    {
        goto error_exit;
    }

    flm_file_path = malloc(strlen(firmware_dir) + strlen(pt->flm_file_name) + 1);
    if(!flm_file_path)
    {
        ESP_LOGE(TAG, "flm_file_path malloc failed");
        status = PTE_MALLOC_FAILED;
        goto error_exit;
    }

    snprintf(flm_file_path, strlen(firmware_dir) + strlen(pt->flm_file_name) + 1, "%s%s", firmware_dir, pt->flm_file_name);
    ESP_LOGI(TAG, "found %s", flm_file_path);

    // load FLM file
    pt->elf_file = rts_elf_load(flm_file_path);
    if(!pt->elf_file)
    {
        ESP_LOGE(TAG, "load %s failed", flm_file_path);
        status = PTE_LOAD_FAILED;
        goto error_exit;
    }

    // ro_size,offset/rw_zi_size
    for(int i = 0; i < pt->elf_file->ehdr->e_shnum; i++)
    {
        if(0 == strcmp("PrgCode", pt->elf_file->shstring + pt->elf_file->shdr[i].sh_name))
        {
            ro_size = pt->elf_file->shdr[i].sh_size;
            PrgCode_offset = pt->elf_file->shdr[i].sh_offset;
        }
        else if(0 == strcmp("PrgData", pt->elf_file->shstring + pt->elf_file->shdr[i].sh_name))
        {
            rw_zi_size += pt->elf_file->shdr[i].sh_size;
        }
    }

    // FlashDevice/Inint/UnInit/EraseChip/EraseSector/ProgramPage
    memset(&pt->algo, 0, sizeof(program_target_t));
    for(int i = 0; i < pt->elf_file->nsyms; i++)
    {
        if(0 == strcmp("FlashDevice", pt->elf_file->string + pt->elf_file->symtab[i].st_name))
        {
            memcpy(&pt->flashDevice, pt->elf_file->data + PrgCode_offset + pt->elf_file->symtab[i].st_value, sizeof(pt->flashDevice));
        }
        else if(0 == strcmp("Init", pt->elf_file->string + pt->elf_file->symtab[i].st_name))
            pt->algo.init = ram_start_addr + header_size + pt->elf_file->symtab[i].st_value;
        else if(0 == strcmp("UnInit", pt->elf_file->string + pt->elf_file->symtab[i].st_name))
            pt->algo.uninit = ram_start_addr + header_size + pt->elf_file->symtab[i].st_value;
        else if(0 == strcmp("EraseChip", pt->elf_file->string + pt->elf_file->symtab[i].st_name))
            pt->algo.erase_chip = ram_start_addr + header_size + pt->elf_file->symtab[i].st_value;
        else if(0 == strcmp("EraseSector", pt->elf_file->string + pt->elf_file->symtab[i].st_name))
            pt->algo.erase_sector = ram_start_addr + header_size + pt->elf_file->symtab[i].st_value;
        else if(0 == strcmp("ProgramPage", pt->elf_file->string + pt->elf_file->symtab[i].st_name))
            pt->algo.program_page = ram_start_addr + header_size + pt->elf_file->symtab[i].st_value;
        else if(0 == strcmp("Verify", pt->elf_file->string + pt->elf_file->symtab[i].st_name))
            pt->algo.verify = ram_start_addr + header_size + pt->elf_file->symtab[i].st_value;
    }
    ESP_LOGI(TAG, "FlashDevice Vers:        0x%04X", pt->flashDevice.Vers);
    ESP_LOGI(TAG, "FlashDevice DevName:     %s", pt->flashDevice.DevName);
    ESP_LOGI(TAG, "FlashDevice DevType:     %d", pt->flashDevice.DevType);
    ESP_LOGI(TAG, "FlashDevice DevAdr:      0x%08lX", pt->flashDevice.DevAdr);
    ESP_LOGI(TAG, "FlashDevice szDev:       0x%08lX", pt->flashDevice.szDev);
    ESP_LOGI(TAG, "FlashDevice szPage:      %ld", pt->flashDevice.szPage);
    ESP_LOGI(TAG, "FlashDevice Res:         %ld", pt->flashDevice.Res);
    ESP_LOGI(TAG, "FlashDevice valEmpty:    0x%02X", pt->flashDevice.valEmpty);
    ESP_LOGI(TAG, "FlashDevice toProg:      %ld ms", pt->flashDevice.toProg);
    ESP_LOGI(TAG, "FlashDevice toErase:     %ld ms", pt->flashDevice.toErase);
    ESP_LOGI(TAG, "FlashDevice Sector Size: 0x%08lX", pt->flashDevice.sectors[0].szSector);

    ESP_LOGI(TAG, "Init          0x%08lX", pt->algo.init);
    ESP_LOGI(TAG, "UnInit        0x%08lX", pt->algo.uninit);
    ESP_LOGI(TAG, "EraseChip     0x%08lX", pt->algo.erase_chip);
    ESP_LOGI(TAG, "EraseSector   0x%08lX", pt->algo.erase_sector);
    ESP_LOGI(TAG, "ProgramPage   0x%08lX", pt->algo.program_page);
    ESP_LOGI(TAG, "Verify        0x%08lX", pt->algo.verify);

    // sys_call_s
    pt->algo.sys_call_s.breakpoint = ram_start_addr + 1;                                                                     // 0x20000001
    pt->algo.sys_call_s.static_base = ram_start_addr + header_size + ro_size;                                                // 0x20000168
    pt->algo.sys_call_s.stack_pointer = ram_start_addr + header_size + ro_size + rw_zi_size + pt->flashDevice.szPage + 1024; // 0x2000096C
    ESP_LOGI(TAG, "BKPT  0x%08lX", pt->algo.sys_call_s.breakpoint);
    ESP_LOGI(TAG, "RSB   0x%08lX", pt->algo.sys_call_s.static_base);
    ESP_LOGI(TAG, "RSP   0x%08lX", pt->algo.sys_call_s.stack_pointer);

    pt->algo.program_buffer = ram_start_addr + header_size + ro_size + rw_zi_size; // 0x2000016C
    pt->algo.algo_start = ram_start_addr;                                          // 0x20000000
    pt->algo.algo_size = header_size + ro_size + rw_zi_size;                       // 0x16C
    pt->algo.algo_blob = (uint32_t *)malloc(pt->algo.algo_size);
    if(!pt->algo.algo_blob)
    {
        ESP_LOGE(TAG, "malloc for algo.algo_blob failed");
        status = PTE_MALLOC_FAILED;
        goto error_exit;
    }
    pt->algo.program_buffer_size = pt->flashDevice.szPage;
    ESP_LOGI(TAG, "program_buffer addr      0x%08lX", pt->algo.program_buffer);
    ESP_LOGI(TAG, "algo_start addr          0x%08lX", pt->algo.algo_start);
    ESP_LOGI(TAG, "algo_size                0x%08lX", pt->algo.algo_size);
    ESP_LOGI(TAG, "algo_blob  addr          0x%08lX", (uint32_t)pt->algo.algo_blob);
    ESP_LOGI(TAG, "program_buffer_size      0x%08lX", pt->algo.program_buffer_size);

    memcpy(pt->algo.algo_blob, blob_header, header_size);
    memcpy((void *)((uint32_t)pt->algo.algo_blob + header_size), pt->elf_file->data + PrgCode_offset, ro_size + rw_zi_size);

    pt->is_flm_loaded = true;

error_exit:
    if(flm_file_path)
        free(flm_file_path);

    return status;
}

static char *get_flm_file_name(void const *handle)
{
    if(!handle)
        return NULL;

    prog_tool_t *pt = (prog_tool_t *)handle;

    return pt->flm_file_name;
}
static prog_tool_err_t find_and_load_hex_file(void const *handle)
{
    prog_tool_t *pt = NULL;
    prog_tool_err_t status = PTE_OK;
    char *hex_file_path = NULL;
    FILE *fp = NULL;

    if(!handle)
    {
        ESP_LOGE(TAG, "handle is NULL");
        status = PTE_PARAM_ERR;
        goto error_exit;
    }
    pt = (prog_tool_t *)handle;
    if(pt->ihex)
    {
        ESP_LOGW(TAG, "hex was loaded");
        status = PTE_OK;
        goto error_exit;
    }

    // find hex file
    status = _find__file(handle, firmware_dir, ".hex", pt->hex_file_name, sizeof(pt->hex_file_name));
    if(status != PTE_OK)
    {
        goto error_exit;
    }

    hex_file_path = malloc(strlen(firmware_dir) + strlen(pt->hex_file_name) + 1);
    if(!hex_file_path)
    {
        ESP_LOGE(TAG, "hex_file_path malloc failed");
        status = PTE_MALLOC_FAILED;
        goto error_exit;
    }
    sprintf(hex_file_path, "%s%s", firmware_dir, pt->hex_file_name);
    ESP_LOGI(TAG, "found %s", hex_file_path);

    // open hex file
    fp = fopen(hex_file_path, "r");
    if(!fp)
    {
        ESP_LOGE(TAG, "open %s falied", hex_file_path);
        status = PTE_OPEN_FILE_FAIL;
        goto error_exit;
    }

    // pares hex file
    pt->ihex = ihex_new();
    if(!pt->ihex)
    {
        ESP_LOGE(TAG, "ihex_new failed");
        status = PTE_MALLOC_FAILED;
        goto error_exit;
    }

    uint8_t md5_hash[16];
    struct MD5Context md5;
    MD5Init(&md5);
    uint8_t buf[16];
    size_t read_size;
    while(!feof(fp))
    {
        read_size = fread(buf, 1, 16, fp);
        MD5Update(&md5, buf, read_size);
    }
    MD5Final(md5_hash, &md5);

    for(int i = 0; i < 16; i++) sprintf(pt->md5_str + i * 2, "%02X", md5_hash[i]);

    ESP_LOGI(TAG, "MD5:%s", pt->md5_str);
    fseek(fp, 0, SEEK_SET);

    if(0 != ihex_parse_file(pt->ihex, fp))
    {
        ESP_LOGE(TAG, "hex file parse failed");
        ihex_delete(pt->ihex);
        pt->ihex = NULL;
        status = PTE_LOAD_FAILED;
        goto error_exit;
    }

    pt->hex_checksum = 0;
    ESP_LOGW(TAG, "hex size:%ld", pt->ihex->segments->data_size);
    for(uint32_t i = 0; i < pt->ihex->segments->data_size; i++)
    {
        pt->hex_checksum += pt->ihex->segments->data[i];
    }
    ESP_LOGW(TAG, "hex checksum:%d", pt->hex_checksum);

    pt->is_hex_loaded = true;

error_exit:

    if(hex_file_path)
        free(hex_file_path);
    if(fp)
        fclose(fp);

    return status;
}

static char *get_hex_file_name(void const *handle)
{
    if(!handle)
        return NULL;

    prog_tool_t *pt = (prog_tool_t *)handle;

    return pt->hex_file_name;
}

static uint16_t get_hex_file_checksum(void const *handle)
{
    if(!handle)
        return 0;

    prog_tool_t *pt = (prog_tool_t *)handle;

    return pt->hex_checksum;
}

char *get_hex_md5(void const *handle)
{
    if(!handle)
        return NULL;

    prog_tool_t *pt = (prog_tool_t *)handle;

    return pt->md5_str;
}

static prog_tool_err_t start_download(void const *handle)
{
    prog_tool_t *pt = NULL;
    prog_tool_err_t status = PTE_OK;
    uint8_t *buffer = NULL;

    int64_t start_ts = esp_timer_get_time();

    if(!handle)
    {
        ESP_LOGE(TAG, "handle is NULL");
        status = PTE_PARAM_ERR;
        goto error_exit;
    }

    pt = (prog_tool_t *)handle;

    if((!pt->is_flm_loaded) && (!pt->is_hex_loaded))
    {
        ESP_LOGE(TAG, "resource not ready");
        status = PTE_NOT_READY;
        goto error_exit;
    }

    buffer = (uint8_t *)malloc(pt->flashDevice.sectors[0].szSector > pt->flashDevice.szPage ? pt->flashDevice.sectors[0].szSector : pt->flashDevice.szPage);
    if(!buffer)
    {
        ESP_LOGE(TAG, "bufferer malloc failed");
        status = PTE_MALLOC_FAILED;
        goto error_exit;
    }

    // step1: init swd
    if(0 == swd_init_debug())
    {
        ESP_LOGE(TAG, "swd_init_debug failed");
        status = PTE_SWD_INIT_ERR;
        goto error_exit;
    }

    // staep: init target flash
    if(0 != target_flash_init(&pt->algo, pt->ihex->segments->adr_start))
    {
        ESP_LOGE(TAG, "target_flash_init failed");
        status = PTE_TARGET_FLASH_INIT_ERR;
        goto error_exit;
    }

    // step3: erase sectors or chip
    if(!pt->api.is_erase_chip)
    {
        for(uint32_t addr = 0; addr < pt->ihex->segments->data_size; addr += pt->flashDevice.sectors[0].szSector)
        {
            ESP_LOGI(TAG, "erase Sector  addr:0x%08lX  Size:%ld", pt->ihex->segments->adr_start + addr, pt->flashDevice.sectors[0].szSector);
            if(0 != target_flash_erase_sector(&pt->algo, pt->ihex->segments->adr_start + addr))
            {
                ESP_LOGE(TAG, "erase sector failed");
                status = PTE_ERASE_SECTOR_FAILED;
                goto error_exit;
            }

            if(0 == swd_read_memory(pt->ihex->segments->adr_start + addr, buffer, pt->flashDevice.sectors[0].szSector))
            {
                ESP_LOGE(TAG, "read flash failed");
                status = PTE_READ_FLASH_ERR;
                goto error_exit;
            }

            for(uint32_t i = 0; i < pt->flashDevice.sectors[0].szSector; i++)
            {
                if(0xFF != buffer[i])
                {
                    ESP_LOGE(TAG, "expected 0xFF, but was 0x%02X", buffer[i]);
                    status = PTE_ERASE_SECTOR_FAILED;
                    goto error_exit;
                }
            }
            ESP_LOGI(TAG, "erase sectors success");
        }
    }
    else
    {
        ESP_LOGW(TAG, "try use erase chip");
        if(0 != target_flash_erase_chip(&pt->algo))
        {
            ESP_LOGE(TAG, "erase chip failed");
            status = PTE_ERASE_CHIP_FAILED;
            goto error_exit;
        }

        for(uint32_t addr = 0; addr < pt->ihex->segments->data_size; addr += pt->flashDevice.sectors[0].szSector)
        {
            if(0 == swd_read_memory(pt->ihex->segments->adr_start + addr, buffer, pt->flashDevice.sectors[0].szSector))
            {
                ESP_LOGE(TAG, "read flash failed");
                status = PTE_READ_FLASH_ERR;
                goto error_exit;
            }
            for(uint32_t i = 0; i < pt->flashDevice.sectors[0].szSector; i++)
            {
                if(0xFF != buffer[i])
                {
                    ESP_LOGE(TAG, "expected 0xFF, but was 0x%02X", buffer[i]);
                    status = PTE_ERASE_CHIP_FAILED;
                    goto error_exit;
                }
            }
        }
        ESP_LOGI(TAG, "erase chip success");
    }

    // step4: program
    for(uint32_t addr = 0; addr < pt->ihex->segments->data_size; addr += pt->flashDevice.szPage)
    {
        uint32_t writeSize = (pt->ihex->segments->data_size - addr) >= pt->flashDevice.szPage ? pt->flashDevice.szPage : (pt->ihex->segments->data_size - addr);
        ESP_LOGI(TAG, "program page addr:0x%08lX  size:%ld", pt->ihex->segments->adr_start + addr, writeSize);
        if(ERROR_SUCCESS != target_flash_program_page(&pt->algo, pt->ihex->segments->adr_start + addr, &pt->ihex->segments->data[addr], writeSize))
        {
            ESP_LOGE(TAG, "program page failed");
            status = PTE_PROGRAM_PAGE_FAILED;
            goto error_exit;
        }
    }

    // staep5: uninit target flash
    if(0 != target_flash_uninit(&pt->algo))
    {
        ESP_LOGE(TAG, "target_flash_uninit failed");
        status = PTE_TARGET_FLASH_UNINIT_ERR;
        goto error_exit;
    }

    // step6: verify
    for(uint32_t addr = 0; addr < pt->ihex->segments->data_size; addr += pt->flashDevice.szPage)
    {
        uint32_t readSize = (pt->ihex->segments->data_size - addr) >= pt->flashDevice.szPage ? pt->flashDevice.szPage : (pt->ihex->segments->data_size - addr);
        ESP_LOGI(TAG, "verify page addr:0x%08lX  size:%ld", pt->ihex->segments->adr_start + addr, readSize);
        if(0 == swd_read_memory(pt->ihex->segments->adr_start + addr, buffer, readSize))
        {
            ESP_LOGE(TAG, "read flash failed");
            status = PTE_READ_FLASH_ERR;
            goto error_exit;
        }

        if(memcmp(&pt->ihex->segments->data[addr], buffer, readSize) != 0)
        {
            ESP_LOGE(TAG, "verify failed");
            status = PTE_VERIFICATION_FAILED;
            goto error_exit;
        }
    }
    ESP_LOGI(TAG, "verify success");

error_exit:
    safe_free((void **)&buffer);

    int64_t ts_s;
    int64_t ts_ms;
    int64_t ts_us;
    ts_us = esp_timer_get_time() - start_ts;
    ts_s = ts_us / 1000000;
    ts_ms = (ts_us / 1000) % 1000;
    ts_us = ts_us % 1000;
    ESP_LOGW(TAG, "use time: %lld.%lld s + %lld us", ts_s, ts_ms, ts_us);

    return status;
}