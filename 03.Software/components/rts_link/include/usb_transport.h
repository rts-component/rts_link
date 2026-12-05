#pragma once

namespace rtslink {

class Dap;

// USB transport abstraction (usb -> dap). Implement this to use another
// USB stack; the CMSIS-DAP core stays untouched.
class UsbTransport {
public:
    virtual ~UsbTransport() = default;

    // Register descriptors and start the device stack.
    virtual bool init() = 0;

    // Process pending DAP requests. Blocks briefly when the bus is idle.
    virtual void poll() = 0;
};

} // namespace rtslink
