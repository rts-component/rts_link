#include "cherry_dap_cdc_rtt_view.h"
#include "cherry_usb_cfg.h"
#include "DAP_config.h"
#include "rtt_view.h"
#include "FreeRTOS.h"
#include "nvs_flash.h"
#include "nvs.h"

#define STORAGE_NAMESPACE "storage"

void usbd_cdc_acm_bulk_out(uint8_t busid, uint8_t ep, uint32_t nbytes);
void usbd_cdc_acm_bulk_in(uint8_t busid, uint8_t ep, uint32_t nbytes);

USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t read_buffer[DAP_PACKET_SIZE];
volatile bool ep_tx_busy_flag = false;
volatile uint32_t ep_rx_read_data_size = 0;

static bool DTR_enabled = false;

struct usbd_endpoint cdc_out_ep = {
    .ep_addr = CDC_OUT_EP,
    .ep_cb = usbd_cdc_acm_bulk_out};

struct usbd_endpoint cdc_in_ep = {
    .ep_addr = CDC_IN_EP,
    .ep_cb = usbd_cdc_acm_bulk_in};

void cherry_dap_cdc_rtt_view_event_handler(uint8_t busid, uint8_t event)
{
    (void)busid;
    switch(event)
    {
    case USBD_EVENT_RESET:
        break;
    case USBD_EVENT_CONNECTED:
        break;
    case USBD_EVENT_DISCONNECTED:
        break;
    case USBD_EVENT_RESUME:
        break;
    case USBD_EVENT_SUSPEND:
        break;
    case USBD_EVENT_CONFIGURED:
        /* setup first out ep read transfer */
        ep_tx_busy_flag = false;
        usbd_ep_start_read(busid, CDC_OUT_EP, read_buffer, sizeof(read_buffer));
        break;
    case USBD_EVENT_SET_REMOTE_WAKEUP:
        break;
    case USBD_EVENT_CLR_REMOTE_WAKEUP:
        break;

    default:
        break;
    }
}
typedef struct
{
    uint32_t ram_addr;
    uint32_t ram_size;
} rtt_info_t;
rtt_info_t rtt_info = {0, 0};
void usbd_cdc_acm_set_dtr(uint8_t busid, uint8_t intf, bool dtr)
{
    (void)busid;
    (void)intf;

    if(dtr)
    {
        USB_LOG_RAW("DTR enabled\r\n");
        DTR_enabled = true;
        ep_tx_busy_flag = true;
        char rtt_init_cmd[64];
        snprintf(rtt_init_cmd, sizeof(rtt_init_cmd), "\n\nRTT(0x%08lX,0x%lX)\n", rtt_info.ram_addr, rtt_info.ram_size);

        usbd_ep_start_write(0, CDC_IN_EP, (uint8_t *)rtt_init_cmd, strlen(rtt_init_cmd));
    }
    else
    {
        USB_LOG_RAW("DTR disabled\r\n");
        DTR_enabled = false;
    }
}

void usbd_cdc_acm_set_line_coding(uint8_t busid, uint8_t intf, struct cdc_line_coding *line_coding)
{
    (void)busid;
    (void)intf;
    (void)line_coding;

    USB_LOG_RAW("usbd_cdc_acm_set_line_coding\n");
    esp_err_t err;
    nvs_handle_t my_handle;
    size_t rtt_info_size = sizeof(rtt_info_t);

    err = nvs_open(STORAGE_NAMESPACE, NVS_READONLY, &my_handle);
    if(err == ESP_OK)
    {
        err = nvs_get_blob(my_handle, "rtt_info", &rtt_info, &rtt_info_size);
    }
    USB_LOG_RAW("rtt info  ram addr: 0x%08lX  size: 0x%08lX\n", rtt_info.ram_addr, rtt_info.ram_size);

    if((rtt_info.ram_addr != 0) && (rtt_info.ram_size != 0)) rtt_view_init(rtt_info.ram_addr, rtt_info.ram_size);
}

void usbd_cdc_acm_bulk_out(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    // USB_LOG_RAW("actual out len:%d\r\n", nbytes);
    ep_rx_read_data_size = nbytes;
}

void usbd_cdc_acm_bulk_in(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    // USB_LOG_RAW("actual in len:%d\r\n", nbytes);

    if((nbytes % usbd_get_ep_mps(busid, ep)) == 0 && nbytes)
    {
        /* send zlp */
        usbd_ep_start_write(busid, CDC_IN_EP, NULL, 0);
    }
    else
    {
        ep_tx_busy_flag = false;
    }
}

#include "cherry_dap.h"
#define BUFFER_SIZE_UP   (64) // that is USB packet size 64
#define BUFFER_SIZE_DOWN (16)

static uint8_t rtt_buffer_up[BUFFER_SIZE_UP];

void cherry_dap_cdc_rtt_view_handle(void)
{
    static uint32_t delay = 0;

    // DTR 用于命令输入
    if(DTR_enabled)
    {
        if(ep_rx_read_data_size)
        {
            uint32_t ram_start_addr = 0;
            uint32_t ram_size = 0;
            int ret = sscanf((const char *)read_buffer, "RTT(0x%08lX,0x%lX)", &ram_start_addr, &ram_size);
            if(ret == 2)
            {
                rtt_info.ram_addr = ram_start_addr;
                rtt_info.ram_size = ram_size;
                USB_LOG_RAW("RTT View command: ram_start_addr=0x%08lX, ram_size=0x%lX\r\n", rtt_info.ram_addr, rtt_info.ram_size);

                nvs_handle_t my_handle;
                esp_err_t err = nvs_open(STORAGE_NAMESPACE, NVS_READWRITE, &my_handle);
                if(err == ESP_OK)
                {
                    err = nvs_set_blob(my_handle, "rtt_info", &rtt_info, sizeof(rtt_info));
                }

                rtt_view_init(rtt_info.ram_addr, rtt_info.ram_size);
                ep_tx_busy_flag = true;
                uint8_t rtt_init_cmd[] = "RTT set up success\r\n";
                usbd_ep_start_write(0, CDC_IN_EP, rtt_init_cmd, sizeof(rtt_init_cmd) - 1);
            }
            else
            {
                USB_LOG_RAW("RTT View command error\r\n");
                ep_tx_busy_flag = true;
                uint8_t rtt_init_cmd[] = "format error\r\n";
                usbd_ep_start_write(0, CDC_IN_EP, rtt_init_cmd, sizeof(rtt_init_cmd) - 1);
            }

            ep_rx_read_data_size = 0;
            /* setup next out ep read transfer */
            usbd_ep_start_read(0, CDC_OUT_EP, read_buffer, sizeof(read_buffer));
        }
    }
    else if(rtt_view_is_initialized())
    {
        if((!rtt_view_is_connected()) && (xTaskGetTickCount() > delay))
        {
            static uint32_t try_fail_count = 0;

            // try to find rtt
            if(rtt_view_read_rtt_header())
            {
                USB_LOG_RAW("RTT View connected\r\n");
                try_fail_count = 0;
                delay = 0;
            }
            else
            {
                if(try_fail_count < 3)
                {
                    try_fail_count++;
                    if(try_fail_count == 3)
                    {
                        try_fail_count = 0;
                        rtt_view_uninit();
                    }
                }
                delay = xTaskGetTickCount() + 1000; // 1s
            }
        }

        if(!ep_tx_busy_flag)
        {
            uint32_t read_size = 0;
            read_size = rtt_view_read(rtt_buffer_up, sizeof(rtt_buffer_up));
            if(read_size)
            {
                // ESP_LOG_BUFFER_HEXDUMP(TAG, rtt_buffer_up, read_size, ESP_LOG_INFO);
                ep_tx_busy_flag = true;
                usbd_ep_start_write(0, CDC_IN_EP, rtt_buffer_up, read_size);
            }
        }

        if(ep_rx_read_data_size)
        {
            uint32_t len = 0;
            len = rtt_view_write(read_buffer, ep_rx_read_data_size);
            // USB_LOG_RAW("rtt write len:%d\r\n", len);

            ep_rx_read_data_size = 0;
            /* setup next out ep read transfer */
            usbd_ep_start_read(0, CDC_OUT_EP, read_buffer, sizeof(read_buffer));
        }
    }
    else
    {
        if(ep_rx_read_data_size)
        {
            ep_rx_read_data_size = 0;
            /* setup next out ep read transfer */
            usbd_ep_start_read(0, CDC_OUT_EP, read_buffer, sizeof(read_buffer));

            ep_tx_busy_flag = true;
            uint8_t rtt_init_cmd[] = "RTT uninitialized\r\n";
            usbd_ep_start_write(0, CDC_IN_EP, rtt_init_cmd, sizeof(rtt_init_cmd) - 1);
        }
    }
}