#ifndef __CHERRYUSB_MSC_H__
#define __CHERRYUSB_MSC_H__
#include "usbd_core.h"

void cherryUSB_msc_init(void (*event_handler)(uint8_t busid, uint8_t event));
void cherryUSB_msc_deinit(void);

#endif