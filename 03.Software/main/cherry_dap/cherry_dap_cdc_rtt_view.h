#ifndef _CHERRY_DAP_CDC_RTT_VIEW_
#define _CHERRY_DAP_CDC_RTT_VIEW_
#include "usbd_core.h"
#include "usbd_cdc.h"

extern struct usbd_endpoint cdc_out_ep;
extern struct usbd_endpoint cdc_in_ep;

void cherry_dap_cdc_rtt_view_event_handler(uint8_t busid, uint8_t event);
void cherry_dap_cdc_rtt_view_handle(void);

#endif