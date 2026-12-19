#pragma once

namespace rtslink {

class Dap;

// CMSIS-DAP v2 (WinUSB bulk) transport implemented with CherryUSB.
class UsbCherryUsb {
public:
    explicit UsbCherryUsb(Dap &dap);

    // Register descriptors and start the device stack.
    bool init();

    // Stop the device stack and release the USB peripheral so another device
    // class (for example USB mass storage) can use it. init() re-starts DAP.
    void deinit();

    // Process pending DAP requests. Blocks briefly when the bus is idle.
    void poll();

private:
    Dap &dap_;
};

} // namespace rtslink
