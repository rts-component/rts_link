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

// Hardware abstraction: everything that depends on the MCU / board.
// A new port only has to implement this interface.
class Probe {
public:
    virtual ~Probe() = default;

    // A Probe may be shared by independent users (for example CMSIS-DAP and
    // the offline flasher). Claim it for the duration of a session so their
    // wire operations cannot interleave.
    bool try_acquire(const void *owner) noexcept
    {
        if (owner == nullptr) {
            return false;
        }
        const void *unowned = nullptr;
        return owner_.compare_exchange_strong(unowned, owner,
                                              std::memory_order_acquire,
                                              std::memory_order_relaxed);
    }

    // Initialize once for temporary command leases, or force a fresh idle
    // state when opening a new long-lived session.
    bool init(const void *owner, bool force = false)
    {
        if (!is_owned_by(owner)) {
            return false;
        }
        if (initialized_ && !force) {
            return true;
        }
        if (!init_impl()) {
            initialized_ = false;
            return false;
        }
        initialized_ = true;
        return true;
    }

    bool deinit(const void *owner)
    {
        if (!is_owned_by(owner)) {
            return false;
        }
        if (initialized_) {
            deinit_impl();
            initialized_ = false;
        }
        return true;
    }

    // Only the owner that acquired the Probe may release it. Releasing a
    // temporary command lease does not deinitialize the hardware.
    bool release(const void *owner) noexcept
    {
        if (owner == nullptr) {
            return false;
        }
        const void *expected = owner;
        return owner_.compare_exchange_strong(expected, nullptr,
                                              std::memory_order_release,
                                              std::memory_order_relaxed);
    }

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

protected:
    virtual bool init_impl() = 0;
    virtual void deinit_impl() = 0;

private:
    bool is_owned_by(const void *owner) const noexcept
    {
        return (owner != nullptr) &&
               (owner_.load(std::memory_order_acquire) == owner);
    }

    std::atomic<const void *> owner_{nullptr};
    bool initialized_ = false;
};

} // namespace rtslink
