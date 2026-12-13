#pragma once

namespace rtslink {

class Dap;

// CMSIS-DAP v2 (WinUSB bulk) transport implemented with CherryUSB.
class UsbCherryUsb {
public:
    explicit UsbCherryUsb(Dap &dap);

    // Register descriptors and start the device stack.
    bool init();

    // Process pending DAP requests. Blocks briefly when the bus is idle.
    void poll();

private:
    Dap &dap_;
};

} // namespace rtslink
