#pragma once

#include "usb_transport.h"

namespace rtslink {

class Dap;

// CMSIS-DAP v2 (WinUSB bulk) transport implemented with CherryUSB.
class UsbCherryUsb final : public UsbTransport {
public:
    explicit UsbCherryUsb(Dap &dap);

    bool init() override;
    void poll() override;

private:
    Dap &dap_;
};

} // namespace rtslink
