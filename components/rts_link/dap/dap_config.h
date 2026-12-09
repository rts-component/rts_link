#pragma once

#include <cstdint>

namespace rtslink {

// Maximum CMSIS-DAP command/response size for one USB frame.
// Full-Speed bulk endpoints use 64 bytes.
#ifndef DAP_PACKET_SIZE
#define DAP_PACKET_SIZE 64
#endif

// Number of request/response buffers queued between USB and the DAP core.
#ifndef DAP_PACKET_COUNT
#define DAP_PACKET_COUNT 4
#endif

#ifndef DAP_TIMESTAMP_CLOCK
#define DAP_TIMESTAMP_CLOCK 1000000u
#endif

#ifndef DAP_VERSION
#define DAP_VERSION "2.1.0"
#endif

#ifndef DAP_VID
#define DAP_VID 0x0D28
#endif

#ifndef DAP_PID
#define DAP_PID 0x0204
#endif

#ifndef DAP_PRODUCT_NAME
#define DAP_PRODUCT_NAME "CMSIS-DAP"
#endif

#ifndef DAP_MANUFACTURER_NAME
#define DAP_MANUFACTURER_NAME "rts-link"
#endif

} // namespace rtslink
