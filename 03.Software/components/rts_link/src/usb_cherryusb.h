#pragma once

#include "usb_transport.h"

namespace rtslink {

class Dap;

// CMSIS-DAP v2 (WinUSB bulk) transport implemented with CherryUSB.
class UsbCherryUsb final : public UsbTransport {
public:
    UsbCherryUsb(Dap &dap, const char *manufacturer, const char *product, const char *serial);

    bool init() override;
    void poll() override;

private:
    Dap &dap_;
    const char *manufacturer_;
    const char *product_;
    const char *serial_;
};

} // namespace rtslink
