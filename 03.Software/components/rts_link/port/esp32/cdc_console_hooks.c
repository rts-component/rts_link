/*
 * CDC-ACM modem control for the rts-link console port.
 *
 * Compiled as C because usb_cdc.h uses struct __PACKED declarations that a C++
 * compiler rejects. The weak stubs the class driver ships would answer
 * GET_LINE_CODING with whatever happened to be on the stack, which some host
 * drivers dislike.
 */
#include <stdbool.h>
#include <stdint.h>

// usb_def.h/usb_util.h must come first: usb_cdc.h uses __PACKED without
// defining it.
#include "usbd_core.h"
#include "usbd_cdc_acm.h"

#include "cdc_console.h"

static struct cdc_line_coding s_line_coding = {
    .dwDTERate = 115200,
    .bCharFormat = 0,
    .bParityType = 0,
    .bDataBits = 8,
};

static volatile bool s_dtr = false;
static volatile bool s_connect_event = false;

bool cdc_console_connected(void)
{
    return s_dtr;
}

bool cdc_console_take_connect_event(void)
{
    if (!s_connect_event) {
        return false;
    }
    s_connect_event = false;
    return true;
}

void usbd_cdc_acm_set_dtr(uint8_t busid, uint8_t intf, bool dtr)
{
    (void)busid;
    (void)intf;
    if (dtr && !s_dtr) {
        s_connect_event = true;
    }
    s_dtr = dtr;
}

void usbd_cdc_acm_set_rts(uint8_t busid, uint8_t intf, bool rts)
{
    (void)busid;
    (void)intf;
    (void)rts;
}

void usbd_cdc_acm_get_line_coding(uint8_t busid, uint8_t intf, struct cdc_line_coding *line_coding)
{
    (void)busid;
    (void)intf;
    *line_coding = s_line_coding;
}

void usbd_cdc_acm_set_line_coding(uint8_t busid, uint8_t intf, struct cdc_line_coding *line_coding)
{
    (void)busid;
    (void)intf;
    s_line_coding = *line_coding;
    // Windows issues this whenever an application opens the port, which makes
    // it a second "host attached" cue next to DTR.
    s_connect_event = true;
}

void usbd_cdc_acm_send_break(uint8_t busid, uint8_t intf)
{
    (void)busid;
    (void)intf;
}
