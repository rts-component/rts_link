/*
 * Copyright (c) 2025, Max.Zheng
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Change Logs:
 * Date             Author   		Notes
 * 2025-06-21       Max.Zheng    	first add
 */
#include "rtt_view.h"
#include "swd_host.h"
#include "string.h"
#include "esp_log.h"

#define TAG           "[RTT_VIEW]"

#define RTT_SIGNATURE "SEGGER RTT"

typedef struct
{
    const char *sName;
    char *pBuffer;
    uint32_t SizeOfBuffer;
    uint32_t WrOff;
    volatile uint32_t RdOff;
    uint32_t Flags;
} rtt_view_buffer_up_t;

typedef struct
{
    const char *sName;
    char *pBuffer;
    uint32_t SizeOfBuffer;
    volatile uint32_t WrOff;
    uint32_t RdOff;
    uint32_t Flags;
} rtt_view_buffer_down_t;

typedef struct
{
    char acID[16];
    int MaxNumUpBuffers;
    int MaxNumDownBuffers;
    // rtt_view_buffer_up_t up[n];
    // rtt_view_buffer_down_t down[n];
} rtt_view_header_t;

static uint32_t ram_start_addr = 0;
static uint32_t ram_size = 0;
static uint32_t rtt_view_header_addr = 0;
static uint32_t rtt_view_buffer_up0_addr = 0;
static uint32_t rtt_view_buffer_down0_addr = 0;
static uint32_t swd_read_write_err_count = 0;

void rtt_view_init(uint32_t start_addr, uint32_t size)
{
    esp_rom_printf("RTT View Init: start_addr=0x%08lX, size=0x%lX\r\n", start_addr, size);
    ram_start_addr = start_addr;
    ram_size = size;
    rtt_view_header_addr = 0;
    rtt_view_buffer_up0_addr = 0;
    rtt_view_buffer_down0_addr = 0;
    swd_read_write_err_count = 0;
}

bool rtt_view_is_initialized(void)
{
    return ((ram_start_addr != 0) && (ram_size != 0)) ? true : false;
}

static void rtt_view_set_disconnected(void)
{
    ESP_LOGW(TAG, "RTT View Disconnected");
    rtt_view_header_addr = 0;
    rtt_view_buffer_up0_addr = 0;
    rtt_view_buffer_down0_addr = 0;
    swd_read_write_err_count = 0;
}

void rtt_view_uninit(void)
{
    ESP_LOGI(TAG, "RTT View Uninit");
    ram_start_addr = 0;
    ram_size = 0;
    rtt_view_set_disconnected();
}

bool rtt_view_is_connected(void)
{
    return (rtt_view_header_addr != 0) ? true : false;
}

static rtt_view_header_t *rtt_view_fast_read_rtt_header(uint32_t addr)
{
    static rtt_view_header_t rtt_view_header;
    if(swd_read_memory(addr, (uint8_t *)&rtt_view_header, sizeof(rtt_view_header_t)) == 0)
    {
        ESP_LOGE(TAG, "Failed to read memory at address 0x%08lX", addr);
        swd_read_write_err_count++;
        return 0;
    }

    if(memcmp(rtt_view_header.acID, RTT_SIGNATURE, sizeof(RTT_SIGNATURE) - 1) == 0)
    {
        // update the rtt_view_header info
        rtt_view_header_addr = addr;
        rtt_view_buffer_up0_addr = rtt_view_header_addr + sizeof(rtt_view_header_t);
        rtt_view_buffer_down0_addr = rtt_view_buffer_up0_addr + rtt_view_header.MaxNumUpBuffers * sizeof(rtt_view_buffer_up_t);
        ESP_LOGI(TAG, "rtt_view_header_t addr: 0x%08lX", rtt_view_header_addr);
        ESP_LOGI(TAG, "acID: %s", rtt_view_header.acID);
        ESP_LOGI(TAG, "MaxNumUpBuffers: %d", rtt_view_header.MaxNumUpBuffers);
        ESP_LOGI(TAG, "MaxNumDownBuffers: %d", rtt_view_header.MaxNumDownBuffers);
        ESP_LOGI(TAG, "up[0] addr: 0x%08lX", rtt_view_buffer_up0_addr);
        ESP_LOGI(TAG, "down[0] addr: 0x%08lX", rtt_view_buffer_down0_addr);

        return &rtt_view_header;
    }

    return 0;
}

bool rtt_view_read_rtt_header(void)
{
    if(ram_start_addr == 0 || ram_size == 0)
    {
        ESP_LOGW(TAG, "RTT View not initialized");
        return false;
    }

    if(0 == swd_init_debug())
    {
        ESP_LOGE(TAG, "swd_init_debug failed");
        return false;
    }

    // find the RTT signature in the specified RAM range
    uint8_t *buffer = NULL;
    uint32_t addr = ram_start_addr;
    uint32_t size = ram_size;
    uint32_t match_cnt = 0;
    bool is_rtt_header_found = false;

// Allocate a buffer for reading RTT header
#define RTT_VIEW_READ_BUFFER_SIZE 1024
    buffer = (uint8_t *)malloc(RTT_VIEW_READ_BUFFER_SIZE); // 1KB buffer for reading
    if(buffer == NULL)
    {
        ESP_LOGE(TAG, "Failed to allocate memory for RTT header read buffer");
        return false;
    }

    do
    {
        // read a block of memory
        uint32_t read_size = (size > RTT_VIEW_READ_BUFFER_SIZE) ? RTT_VIEW_READ_BUFFER_SIZE : size;
        if(swd_read_memory(addr, buffer, read_size) == 0)
        {
            ESP_LOGE(TAG, "Failed to read memory at address 0x%08lX", addr);
            swd_read_write_err_count++;
            free(buffer);
            return false;
        }
        // seching the RTT signature in the read buffer
        for(uint32_t i = 0; i < read_size; i++)
        {
            switch(match_cnt)
            {
            case 0: //'S'
                if(buffer[i] == RTT_SIGNATURE[0]) match_cnt++;
                else match_cnt = 0;
                break;
            case 1: //'E'
                if(buffer[i] == RTT_SIGNATURE[1]) match_cnt++;
                else match_cnt = 0;
                break;
            case 2: //'G'
                if(buffer[i] == RTT_SIGNATURE[2]) match_cnt++;
                else match_cnt = 0;
                break;
            case 3: //'G'
                if(buffer[i] == RTT_SIGNATURE[3]) match_cnt++;
                else match_cnt = 0;
                break;
            case 4: //'E'
                if(buffer[i] == RTT_SIGNATURE[4]) match_cnt++;
                else match_cnt = 0;
                break;
            case 5: //'R'
                if(buffer[i] == RTT_SIGNATURE[5]) match_cnt++;
                else match_cnt = 0;
                break;
            case 6: //' '
                if(buffer[i] == RTT_SIGNATURE[6]) match_cnt++;
                else match_cnt = 0;
                break;
            case 7: //'R'
                if(buffer[i] == RTT_SIGNATURE[7]) match_cnt++;
                else match_cnt = 0;
                break;
            case 8: //'T'
                if(buffer[i] == RTT_SIGNATURE[8]) match_cnt++;
                else match_cnt = 0;
                break;
            case 9: //'T'
                if(buffer[i] == RTT_SIGNATURE[9])
                {
                    match_cnt++;
                    is_rtt_header_found = true;
                    addr = addr + i - 9;
                    ESP_LOGI(TAG, "RTT signature found at address 0x%08lX", addr);
                    break;
                }
                else match_cnt = 0;
                break;
            default:
                break;
            }
        }
        // update the remaining size and address
        if(!is_rtt_header_found)
        {
            size -= read_size;
            addr += read_size;
        }

    } while((size > 0) && (!is_rtt_header_found));
    free(buffer);

    if(is_rtt_header_found)
    {
        if(rtt_view_fast_read_rtt_header(addr) == 0) return false;
        else return true;
    }
    else
    {
        ESP_LOGE(TAG, "SEGGER RTT not found !!!");
        return false;
    }
}

uint32_t rtt_view_read(uint8_t *buffer, uint32_t size)
{
    uint32_t read_size = 0;
    static rtt_view_buffer_up_t rtt_view_buffer_up0;

    // Check up0 buffer is available
    if(rtt_view_buffer_up0_addr == 0) return 0;

    // if has read/write error, reset the error count and try to read the RTT header again
    if(swd_read_write_err_count >= 1)
    {
        swd_read_write_err_count = 0;
        if(0 == rtt_view_fast_read_rtt_header(rtt_view_header_addr))
        {
            rtt_view_set_disconnected();
            return 0;
        }
    }

    // Read the RTT buffer up[0] information
    if(swd_read_memory(rtt_view_buffer_up0_addr, (uint8_t *)&rtt_view_buffer_up0, sizeof(rtt_view_buffer_up0)) == 0)
    {
        ESP_LOGE(TAG, "Failed to read RTT buffer up0");
        swd_read_write_err_count++;
        return 0;
    }
    uint32_t up0_addr = (uint32_t)rtt_view_buffer_up0.pBuffer;
    uint32_t bufferSize = rtt_view_buffer_up0.SizeOfBuffer;
    uint32_t wrOff = rtt_view_buffer_up0.WrOff;
    uint32_t rdOff = rtt_view_buffer_up0.RdOff;
    if(wrOff != rdOff)
    {
        read_size = (wrOff > rdOff) ? (wrOff - rdOff) : (bufferSize - rdOff);
        if(read_size > size) read_size = size;

        if(swd_read_memory(up0_addr + rdOff, buffer, read_size) == 0)
        {
            ESP_LOGE(TAG, "Failed to read RTT buffer up[0] data");
            swd_read_write_err_count++;
            return 0;
        }

        if(wrOff < rdOff)
        {
            // Handle wrap-around case
            uint32_t remaining_size = wrOff;
            if(remaining_size > (size - read_size))
            {
                remaining_size = size - read_size;
            }
            if(remaining_size)
            {
                if(swd_read_memory(up0_addr, buffer + read_size, remaining_size) == 0)
                {
                    ESP_LOGE(TAG, "Failed to read RTT buffer up[0] data (remaining part)");
                    swd_read_write_err_count++;
                    return 0;
                }
                read_size += remaining_size;
            }
        }
        rdOff = (rdOff + read_size) % bufferSize;

        // Update the RTT buffer read offset
        if(swd_write_word(rtt_view_buffer_up0_addr + offsetof(rtt_view_buffer_up_t, RdOff), rdOff) == 0)
        {
            ESP_LOGE(TAG, "Failed to update RTT buffer up[0] read offset");
            swd_read_write_err_count++;
            return 0;
        }
    }

    swd_read_write_err_count = 0;
    return read_size;
}

uint32_t rtt_view_write(const uint8_t *data, uint32_t size)
{
    uint32_t write_size = 0;

    // Check down0 buffer is available
    if(rtt_view_buffer_down0_addr == 0) return 0;

    // if has read/write error, reset the error count and try to read the RTT header again
    if(swd_read_write_err_count >= 1)
    {
        swd_read_write_err_count = 0;
        if(0 == rtt_view_fast_read_rtt_header(rtt_view_header_addr))
        {
            rtt_view_set_disconnected();
            return 0;
        }
    }

    // Read the RTT buffer down[0] information
    rtt_view_buffer_down_t rtt_view_buffer_down0;
    if(swd_read_memory(rtt_view_buffer_down0_addr, (uint8_t *)&rtt_view_buffer_down0, sizeof(rtt_view_buffer_down0)) == 0)
    {
        ESP_LOGE(TAG, "Failed to read RTT buffer down0");
        swd_read_write_err_count++;
        return 0;
    }

    uint32_t down0_addr = (uint32_t)rtt_view_buffer_down0.pBuffer;
    uint32_t bufferSize = rtt_view_buffer_down0.SizeOfBuffer;
    uint32_t wrOff = rtt_view_buffer_down0.WrOff;
    uint32_t rdOff = rtt_view_buffer_down0.RdOff;
    uint32_t nextWrOff = (wrOff + 1) % bufferSize;

    if(nextWrOff == rdOff)
    {
        ESP_LOGE(TAG, "RTT buffer down[0] is full, cannot write data");
        return 0;
    }

    // Calculate available space
    uint32_t free_space = (rdOff > wrOff) ? (rdOff - wrOff - 1) : (bufferSize - wrOff + rdOff - 1);
    write_size = (size < free_space) ? size : free_space;
    if(write_size == 0)
    {
        ESP_LOGW(TAG, "No space to write in RTT down buffer");
        return 0;
    }

    // Write data to buffer, handle wrap-around
    uint32_t first_part = write_size;
    if((wrOff + write_size) > bufferSize)
    {
        first_part = bufferSize - wrOff;
    }
    // Write first part
    if(swd_write_memory(down0_addr + wrOff, (uint8_t *)data, first_part) == 0)
    {
        ESP_LOGE(TAG, "Failed to write RTT buffer down[0] data (first part)");
        swd_read_write_err_count++;
        return 0;
    }
    // Write second part if needed
    if(write_size > first_part)
    {
        if(swd_write_memory(down0_addr, (uint8_t *)(data + first_part), write_size - first_part) == 0)
        {
            ESP_LOGE(TAG, "Failed to write RTT buffer down[0] data (second part)");
            swd_read_write_err_count++;
            return 0;
        }
    }

    // Update write offset
    wrOff = (wrOff + write_size) % bufferSize;
    if(swd_write_word(rtt_view_buffer_down0_addr + offsetof(rtt_view_buffer_down_t, WrOff), wrOff) == 0)
    {
        ESP_LOGE(TAG, "Failed to update RTT buffer down[0] write offset");
        swd_read_write_err_count++;
        return 0;
    }
    swd_read_write_err_count = 0;
    return write_size;
}
