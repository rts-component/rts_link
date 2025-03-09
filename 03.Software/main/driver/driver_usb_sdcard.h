#ifndef _DRIVER_USB_SDCARD_H_
#define _DRIVER_USB_SDCARD_H_
#include "stdbool.h"

void driver_usb_sdcard_init(void (*status_cb)(bool status));
void driver_usb_sdcard_uninit(void);

#endif
