#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool cherryUSB_msc_init(void (*event_handler)(uint8_t busid, uint8_t event));
void cherryUSB_msc_deinit(void);

#ifdef __cplusplus
}
#endif
