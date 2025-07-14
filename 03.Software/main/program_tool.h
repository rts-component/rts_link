#ifndef _PROGRAM_TOOL_H_
#define _PROGRAM_TOOL_H_
#ifdef __cplusplus
extern "C"
{
#endif

#include "stdint.h"
#include "stdbool.h"

    typedef enum
    {
        PTE_OK = 0,
        PTE_PARAM_ERR,
        PTE_OPEN_DIR_FAIL,
        PTE_OPEN_FILE_FAIL,
        PTE_FILE_NOT_EXIST,
        PTE_MALLOC_FAILED,
        PTE_LOAD_FAILED,
        PTE_NOT_READY,
        PTE_SWD_INIT_ERR,
        PTE_TARGET_FLASH_INIT_ERR,
        PTE_TARGET_FLASH_UNINIT_ERR,
        PTE_ERASE_SECTOR_FAILED,
        PTE_ERASE_CHIP_FAILED,
        PTE_READ_FLASH_ERR,
        PTE_READ_BACK_CHECK_FAILED,
        PTE_PROGRAM_PAGE_FAILED,
        PTE_VERIFICATION_FAILED,
        PTE_TARGET_FLASH_UNINIT_FAILED,

    } prog_tool_err_t;

    typedef struct
    {
        bool is_erase_chip;
        prog_tool_err_t (*find_and_load_flm_file)(void const *handle);
        char *(*get_flm_file_name)(void const *handle);
        prog_tool_err_t (*find_and_load_hex_file)(void const *handle);
        char *(*get_hex_file_name)(void const *handle);
        uint16_t (*get_hex_file_checksum)(void const *handle);
        char *(*get_hex_md5)(void const *handle);
        prog_tool_err_t (*start_download)(void const *handle);
    } prog_tool_api_t;

    prog_tool_api_t *program_tool_new(char const *firmware_dir_path);
    void program_tool_delete(prog_tool_api_t **handle);

#ifdef __cplusplus
}
#endif
#endif