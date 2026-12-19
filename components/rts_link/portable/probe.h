#pragma once

#include <atomic>
#include <cstdint>

namespace rtslink {

// SWD bus behaviour configured by the debugger through CMSIS-DAP.
struct SwdConfig {
    uint8_t turnaround_cycles = 1;
    bool always_data_phase = false;
    uint8_t idle_cycles = 0;
};

// The base class implements portable SWD protocol operations over these
// hardware-specific wire primitives.
class Probe {
public:
    virtual ~Probe() = default;

    bool try_acquire(const void *owner) noexcept;
    bool release(const void *owner) noexcept;

    bool init(const void *owner, bool force = false);
    bool deinit(const void *owner);

    // Approximate SWCLK frequency used for the bit-banged transfers.
    virtual void set_clock(uint32_t hz) = 0;

    void set_swd_config(const SwdConfig &config);
    void swj_sequence(uint32_t count, const uint8_t *data);
    void swd_sequence(uint32_t info, const uint8_t *swdo, uint8_t *swdi);
    uint8_t swd_transfer(uint32_t request, uint32_t *data);

    virtual void swclk_write(bool high) = 0;
    virtual void swdio_write(bool high) = 0;
    virtual void swdio_set_output(bool enabled) = 0;
    virtual bool swdio_read() = 0;
    virtual void delay_clock() = 0;

    void set_pins(uint8_t value, uint8_t select);
    virtual void write_nreset(bool high) = 0;
    virtual uint8_t read_pins() = 0;
    virtual void reset_target() = 0;
    // Ports whose board does not route nRESET return false so callers can fall
    // back to a core reset request instead of silently doing nothing.
    virtual bool has_reset_pin() const { return true; }
    virtual void delay_us(uint32_t us) = 0;

    // Free running 32-bit millisecond counter.
    virtual uint32_t time_tick_ms() = 0;

protected:
    const SwdConfig &swd_config() const noexcept { return swd_config_; }

    virtual bool init_impl() = 0;
    virtual void deinit_impl() = 0;

private:
    bool is_owned_by(const void *owner) const noexcept;
    bool is_owned() const noexcept;

    std::atomic<const void *> owner_{nullptr};
    bool initialized_ = false;
    SwdConfig swd_config_;
};

} // namespace rtslink
