#ifndef _CHERRY_USB_CFG_H_
#define _CHERRY_USB_CFG_H_
#include "usbd_core.h"
#include "usbd_cdc.h"
#include "usbd_msc.h"

#define DAP_IN_EP                0x81
#define DAP_OUT_EP               0x01

#define CDC_IN_EP                0x82
#define CDC_OUT_EP               0x02
#define CDC_INT_EP               0x83

#define MSC_IN_EP                0x84
#define MSC_OUT_EP               0x03

#define USBD_VID                 0x0D28
#define USBD_PID                 0x0204
#define USBD_MAX_POWER           500
#define USBD_LANGID_STRING       1033

#define CMSIS_DAP_INTERFACE_SIZE (9 + 7 + 7)

//#define CONFIG_CHERRYDAP_USE_MSC

#define DAP_INTF_NUM         0
#define CDC_CTRL_INTF_NUM    1
#define CDC_DATA_INTF_NUM    2
#ifdef CONFIG_CHERRYDAP_USE_MSC
#define MSC_INTF_NUM         3
#define CONFIG_MSC_INTF_NUM  1
#define CONFIG_MSC_DESCRIPTOR_LEN (9+7+7)
#else
#define MSC_INTF_NUM         0 // 不用
#define CONFIG_MSC_INTF_NUM  0
#define CONFIG_MSC_DESCRIPTOR_LEN 0
#endif

#define INTF_NUM        (3 + CONFIG_MSC_INTF_NUM) // DAP+CDC(2)+MSC(1)

#define USBD_WINUSB_VENDOR_CODE            0x20

#define USBD_WEBUSB_ENABLE                 0
#define USBD_BULK_ENABLE                   1
#define USBD_WINUSB_ENABLE                 1

/* WinUSB Microsoft OS 2.0 descriptor sizes */
#define WINUSB_DESCRIPTOR_SET_HEADER_SIZE  10
#define WINUSB_FUNCTION_SUBSET_HEADER_SIZE 8
#define WINUSB_FEATURE_COMPATIBLE_ID_SIZE  20

#define FUNCTION_SUBSET_LEN                160
#define DEVICE_INTERFACE_GUIDS_FEATURE_LEN 132

#define USBD_WINUSB_DESC_SET_LEN           (WINUSB_DESCRIPTOR_SET_HEADER_SIZE + USBD_WEBUSB_ENABLE * FUNCTION_SUBSET_LEN + USBD_BULK_ENABLE * FUNCTION_SUBSET_LEN)

#define USBD_NUM_DEV_CAPABILITIES          (USBD_WEBUSB_ENABLE + USBD_WINUSB_ENABLE)

#define USBD_WEBUSB_DESC_LEN               24
#define USBD_WINUSB_DESC_LEN               28

#define USBD_BOS_WTOTALLENGTH              (0x05 +                         \
                               USBD_WEBUSB_DESC_LEN * USBD_WEBUSB_ENABLE + \
                               USBD_WINUSB_DESC_LEN * USBD_WINUSB_ENABLE)

void cherry_usb_task_create(void);
void cherry_usb_task_delete(void);

#endif