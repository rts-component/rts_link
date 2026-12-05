#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// CDC-ACM console carried by the composite device (interfaces 2 and 3, next to
// the CMSIS-DAP WinUSB function). The host sees it as a plain serial port; it
// carries the PikaPython REPL.
//
// Both calls block for at most `timeout_ms`. Read returns the number of bytes
// copied into `buf` (0 when the timeout expired). Write returns the number of
// bytes accepted (0 when the timeout expired, -1 when the port is not usable).
#ifdef __cplusplus
extern "C" {
#endif

int cdc_console_read(uint8_t *buf, size_t len, uint32_t timeout_ms);
int cdc_console_write(const uint8_t *buf, size_t len, uint32_t timeout_ms);

// True while the host keeps the port open (DTR asserted).
bool cdc_console_connected(void);

// True once after the host opened the port (DTR rising edge or SET_LINE_CODING).
// Terminals that do neither produce no event; input still arrives normally, so
// callers treat this only as a cue to re-announce the console.
bool cdc_console_take_connect_event(void);

#ifdef __cplusplus
}
#endif
