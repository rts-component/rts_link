#include <stdio.h>
#include <string.h>
#include <swd_host.h>
#include <esp_log.h>
#include <esp_timer.h>

static const char *TAG = "[test cmsis dap]";

#include "swd_flash.h"
#include "STM32F4xx_1024.c"
uint32_t Flash_Sect_Size = 1024;
uint32_t Flash_Page_Size = 1024;
uint32_t Flash_Start_Addr = 0x08000000;


#include "STM32F103_demo.c"
#define target_bin	STM32F103_demo


extern const program_target_t flash_algo;

#define TEST_RAM_SIZE   (8*1024)

void test_cmsis_dap(void)
{
    error_t error=ERROR_SUCCESS;
    uint8_t *buffer = NULL;
    uint8_t *test_ram_buffer = NULL;
    int64_t start_start_ts;
    int64_t ts_s;
    int64_t ts_ms;
    int64_t ts_us;   
    
    ESP_LOGI(TAG, "test start...");

    buffer=malloc(Flash_Sect_Size>Flash_Page_Size?Flash_Sect_Size:Flash_Page_Size);
    if(!buffer)
    {
       ESP_LOGE(TAG, "bufferer malloc failed"); 
       goto error_end; 
    }

    start_start_ts=esp_timer_get_time();

    if(0 == swd_init_debug())
    {
       ESP_LOGE(TAG, "swd_init_debug failed"); 
       goto error_end;
    }

    uint32_t idcode = 0;
    if(0 == swd_read_idcode(&idcode))
    {
        ESP_LOGE(TAG, "swd_read_idcode failed"); 
        goto error_end;
    }
    ESP_LOGI(TAG, "IDCode: 0x%lX", idcode);

    if(0 == swd_set_target_state_hw(HALT))
    {
        ESP_LOGE(TAG, "swd_halt_target failed"); 
        goto error_end;
    }

    test_ram_buffer = malloc(TEST_RAM_SIZE);
    if(!test_ram_buffer)
    {
        ESP_LOGE(TAG, "test_ram_buffer malloc failed"); 
        goto error_end; 
    }
    memset(test_ram_buffer, 0x5a, TEST_RAM_SIZE);

    int64_t start_ts = esp_timer_get_time();
    if(0 == swd_write_memory(0x20000000, test_ram_buffer, TEST_RAM_SIZE))
    {
        ESP_LOGE(TAG, "swd_write_memory failed"); 
        goto error_end;
    }
    ESP_LOGW(TAG, "Wrote 8KB used %lld us", esp_timer_get_time() - start_ts);

    memset(test_ram_buffer, 0x00, TEST_RAM_SIZE);
    start_ts = esp_timer_get_time();
    if(0 == swd_read_memory(0x20000000,test_ram_buffer,TEST_RAM_SIZE))
    {
        ESP_LOGE(TAG, "swd_read_memory failed"); 
        goto error_end;
    }
    ESP_LOGW(TAG, "Read 8KB used %lld us", esp_timer_get_time() - start_ts);

    for (uint32_t i= 0; i < TEST_RAM_SIZE; i++)
    {
        if(test_ram_buffer[i]!=0x5a)
        {
            ESP_LOGE(TAG,"verification RAM failed expected 0x5A,but test_ram_buffer[%ld]=0x%02X",i,test_ram_buffer[i]);
            goto error_end;
        }
    }
    ESP_LOGI(TAG,"Test RAM Pass");  


    error=target_flash_init(&flash_algo,Flash_Start_Addr);
    if(error != ERROR_SUCCESS)
    {
        ESP_LOGE(TAG,"target_flash_init failed  error code:%d",error);
        goto error_end;
    }
	
	for(uint32_t addr = 0; addr < sizeof(target_bin); addr += Flash_Sect_Size)
	{
        ESP_LOGI(TAG,"erase Sector  addr:0x%08lX  Size:%ld",Flash_Start_Addr + addr,Flash_Sect_Size);
		error = target_flash_erase_sector(&flash_algo,Flash_Start_Addr + addr);
        if(error != ERROR_SUCCESS)
        {
            ESP_LOGE(TAG,"erase sector failed  error code:%d",error);
            goto error_end;
        }

        if(0 ==swd_read_memory(Flash_Start_Addr + addr, buffer, Flash_Sect_Size))
        {
            ESP_LOGE(TAG,"read flash failed");
            goto error_end;
        }
		for(uint32_t i = 0; i < Flash_Sect_Size; i++) 
        {
            if(0xFF != buffer[i])
            {
                ESP_LOGE(TAG,"expected 0xFF, but was 0x%02X",buffer[i]);
                goto error_end;
            }
        }
        ESP_LOGI(TAG,"success");
	}
    //target_flash_erase_chip(&flash_algo);
	
	
	for(uint32_t addr = 0; addr < sizeof(target_bin); addr += Flash_Page_Size)
	{
        ESP_LOGI(TAG,"program page addr:0x%08lX  size:%ld",Flash_Start_Addr + addr,Flash_Page_Size);
        error = target_flash_program_page(&flash_algo,Flash_Start_Addr + addr, &target_bin[addr], Flash_Page_Size);
		if(error != ERROR_SUCCESS)
        {
            ESP_LOGE(TAG,"program page failed  error code:%d",error);
            goto error_end;
        }

        if(0 == swd_read_memory(Flash_Start_Addr + addr, buffer, Flash_Page_Size))
        {
            ESP_LOGE(TAG,"read flash failed");
            goto error_end;
        }
		
		if(memcmp(&target_bin[addr], buffer, (sizeof(target_bin) - addr) > Flash_Page_Size ? Flash_Page_Size : sizeof(target_bin) - addr) != 0)
        {
            ESP_LOGE(TAG,"verification failed");
            goto error_end;
        }
        ESP_LOGI(TAG,"success");
	}
	
    error = target_flash_uninit(&flash_algo);
	if(error != ERROR_SUCCESS)
    {
        ESP_LOGE(TAG,"uninit failed  error code:%d",error);
        goto error_end;
    }
   
    ts_us = esp_timer_get_time() - start_start_ts;
    ts_s  = ts_us/1000000;
    ts_ms = (ts_us/1000)%1000;
    ts_us = ts_us%1000;
    ESP_LOGW(TAG,"test end, use time: %lld.%lld s + %lld us",ts_s,ts_ms,ts_us);

error_end:
    if(buffer)free(buffer);
    if(test_ram_buffer)free(test_ram_buffer);
}