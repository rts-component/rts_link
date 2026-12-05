#pragma once

#include <cstdint>

namespace rtslink {

// SWD bus behaviour configured by the debugger through CMSIS-DAP.
struct SwdConfig {
    uint8_t turnaround_cycles = 1;
    bool always_data_phase = false;
    uint8_t idle_cycles = 0;
};

// Hardware abstraction: everything that depends on the MCU / board.
// A new port only has to implement this interface.
class Probe {
public:
    virtual ~Probe() = default;

    virtual bool init() = 0;
    virtual void deinit() = 0;

    // Approximate SWCLK frequency used for the bit-banged transfers.
    virtual void set_clock(uint32_t hz) = 0;

    virtual void set_swd_config(const SwdConfig &config) = 0;

    // Shift out `count` bits on SWDIO, LSB first (DAP_SWJ_Sequence).
    virtual void swj_sequence(uint32_t count, const uint8_t *data) = 0;

    // Raw full-duplex SWD sequence (DAP_SWD_Sequence).
    virtual void swd_sequence(uint32_t info, const uint8_t *swdo, uint8_t *swdi) = 0;

    // Execute one SWD packet. Returns DAP_TRANSFER_* bits.
    virtual uint8_t swd_transfer(uint32_t request, uint32_t *data) = 0;

    // Drive the selected SWJ pins, bit n corresponds to DAP_SWJ_*.
    virtual void set_pins(uint8_t value, uint8_t select) = 0;

    // Current SWJ pin levels with the same bit layout.
    virtual uint8_t read_pins() = 0;

    // Pulse the target nRESET line (hardware reset).
    virtual void reset_target() = 0;

    virtual void delay_us(uint32_t us) = 0;

    // Free running 32-bit counter running at timestamp_clock() Hz.
    virtual uint32_t timestamp() = 0;
    virtual uint32_t timestamp_clock() const = 0;
};

} // namespace rtslink
