#include "cherry_usb_cfg.h"
#include "cherry_dap.h"
#include "cherry_dap_cdc_rtt_view.h"

static void usbd_event_handler(uint8_t busid, uint8_t event);

void cherry_usb_cfg(uint8_t busid, uint32_t reg_base)
{
    usbd_desc_register(0, &cmsisdap_descriptor);

    /*!< winusb */
    usbd_add_interface(0, &dap_intf);
    usbd_add_endpoint(0, &dap_out_ep);
    usbd_add_endpoint(0, &dap_in_ep);

    /*!< cdc acm */
    usbd_add_interface(0, usbd_cdc_acm_init_intf(0, &intf1));
    usbd_add_endpoint(0, &cdc_out_ep);
    usbd_add_endpoint(0, &cdc_in_ep);

#ifdef CONFIG_CHERRYDAP_USE_MSC
    usbd_add_interface(0, usbd_msc_init_intf(0, &intf3, MSC_OUT_EP, MSC_IN_EP));
#endif

    usbd_initialize(busid, reg_base, usbd_event_handler);
}

static void usbd_event_handler(uint8_t busid, uint8_t event)
{
    cry_dap_usbd_event_handler(busid, event);
    cherry_dap_cdc_rtt_view_event_handler(busid, event);
}


#include "FreeRTOS.h"
static TaskHandle_t cherry_usb_task_handle = NULL;
void cherry_usb_task(void *pvParameters)
{
    static uint32_t cnt=0;
    cherry_usb_cfg(0, ESP_USBD_BASE);

    while(1)
    {
        chry_dap_handle();
        cnt++;
        if(cnt >= 5000)
        {
            cnt = 0;
            vTaskDelay(1);
        }
    }
}

void cherry_usb_task_create(void)
{
    xTaskCreatePinnedToCore(cherry_usb_task, "cherry_usb_task", 4*1024, NULL, 5, &cherry_usb_task_handle, 1);
}

void cherry_usb_task_delete(void)
{
    if(cherry_usb_task_handle != NULL)
    {
        usbd_deinitialize(0);
        vTaskDelete(cherry_usb_task_handle);
        cherry_usb_task_handle = NULL;
    }
}