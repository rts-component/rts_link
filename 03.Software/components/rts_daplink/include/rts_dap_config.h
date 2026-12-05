#pragma once

#include <cstdint>

namespace rts {

// Maximum CMSIS-DAP command/response size for one USB frame.
// Full-Speed bulk endpoints use 64 bytes.
#ifndef RTS_DAP_PACKET_SIZE
#define RTS_DAP_PACKET_SIZE 64
#endif

// Number of request/response buffers queued between USB and the DAP core.
#ifndef RTS_DAP_PACKET_COUNT
#define RTS_DAP_PACKET_COUNT 4
#endif

#ifndef RTS_DAP_TIMESTAMP_CLOCK
#define RTS_DAP_TIMESTAMP_CLOCK 1000000u
#endif

#ifndef RTS_DAP_VERSION
#define RTS_DAP_VERSION "2.1.0"
#endif

#ifndef RTS_DAP_VID
#define RTS_DAP_VID 0x0D28
#endif

#ifndef RTS_DAP_PID
#define RTS_DAP_PID 0x0204
#endif

#ifndef RTS_DAP_PRODUCT_NAME
#define RTS_DAP_PRODUCT_NAME "RTS DAPLink CMSIS-DAP"
#endif

} // namespace rts
