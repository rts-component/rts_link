#pragma once

#include "esp_err.h"

namespace rtslink {

class Probe;
class SwdHost;

// Brings up everything rts_link needs on this board - probe, DAP core, USB
// device - and starts the task that services host requests.
//
// UsbTransport::poll() blocks on the stack's request queue, so it cannot run in
// app_main: app_main only initialises and returns. There is no stop, the link
// lives as long as the device.
esp_err_t rts_link_start_task(void);

// The instances created by rts_link_start_task(), for the application parts
// that need them: SwdHost for the flash() bindings, Probe for the selftest.
// Valid from rts_link_start_task() on.
Probe &rts_link_probe();
SwdHost &rts_link_host();

} // namespace rtslink
