#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool sdcard_c_enter_usb_mode(void);
bool sdcard_c_exit_usb_mode(void);
void *sdcard_c_get_card(void);

#ifdef __cplusplus
}
#endif
