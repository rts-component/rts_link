#ifndef _CHERRY_DAP_H_
#define _CHERRY_DAP_H_

#include "usbd_core.h"
#include "usbd_cdc.h"
#include "usbd_msc.h"
#include "chry_ringbuffer.h"
#include "DAP_config.h"
#include "DAP.h"

#ifdef __cplusplus
extern "C"
{
#endif

    extern const struct usb_descriptor cmsisdap_descriptor;
    extern __ALIGN_BEGIN const uint8_t USBD_WinUSBDescriptorSetDescriptor[];
    extern __ALIGN_BEGIN const uint8_t USBD_BinaryObjectStoreDescriptor[];
    extern char *string_descriptors[];

    extern struct usbd_interface dap_intf;
    extern struct usbd_interface intf1;
    extern struct usbd_interface intf3;

    extern struct usbd_endpoint dap_out_ep;
    extern struct usbd_endpoint dap_in_ep;

    void cry_dap_usbd_event_handler(uint8_t busid, uint8_t event);
    void chry_dap_handle(void);
    void chry_dap_init(void);

#ifdef __cplusplus
}
#endif

#endif