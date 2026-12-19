#pragma once

#include <cstddef>
#include <cstdint>

#include "probe.h"

namespace rtslink {

// Cortex-M core registers, numbered like the DCRSR REGSEL field.
enum class CoreReg : uint8_t {
    R0 = 0,
    R1 = 1,
    R2 = 2,
    R3 = 3,
    R4 = 4,
    R5 = 5,
    R6 = 6,
    R7 = 7,
    R8 = 8,
    R9 = 9,
    R10 = 10,
    R11 = 11,
    R12 = 12,
    Sp = 13,
    Lr = 14,
    Pc = 15,
    Xpsr = 16,
    Msp = 17,
    Psp = 18,
};

enum class HostStatus : uint8_t {
    Ok,
    NotInitialized, // connect() has not run, or the probe refused to start
    InvalidArgument,
    NoTarget,       // nothing sensible on the wire (bad IDCODE, no DP)
    TransferError,  // protocol error: bad ACK or data parity
    TransferFault,  // the target answered FAULT
    TransferWait,   // WAIT never cleared inside the retry budget
    NotHalted,      // the core did not stop in time
    Busy,           // another user owns the Probe
};

// Debug port host: the layer that turns one bit-level Probe into ADIv5 DP/AP
// accesses, CoreDebug register access and target memory transfers.
//
// Everything above the wire is protocol logic, so the only dependency is Probe.
// That is also what makes this class testable off-target: the unit tests drive it
// with a simulated target instead of real pins.
//
// Typical use:
//   SwdHost host(probe);
//   host.set_clock(1000000);
//   host.connect();
//   host.halt();
//   host.write_memory(...);
class SwdHost {
public:
    static constexpr uint32_t kInvalidSelect = 0xFFFFFFFFu;
    static constexpr uint32_t kDefaultWaitRetries = 1000;
    static constexpr uint32_t kDefaultWaitBudgetUs = 1000000;
    static constexpr uint32_t kDefaultHaltTimeoutMs = 50;

    explicit SwdHost(Probe &probe);
    ~SwdHost();

    SwdHost(const SwdHost &) = delete;
    SwdHost &operator=(const SwdHost &) = delete;

    // --- session ----------------------------------------------------------
    // Resets the SWD line, switches a JTAG-state target over, powers the debug
    // port up and checks that an IDCODE actually comes back.
    HostStatus connect();
    void disconnect();
    bool connected() const { return connected_; }
    uint32_t idcode() const { return idcode_; }

    // Frequency and turnaround/idle settings are staged until connect() owns
    // the Probe, then applied to the hardware.
    HostStatus set_clock(uint32_t hz);
    HostStatus set_swd_config(const SwdConfig &config);

    // How long a WAIT response is retried before it is reported as an error.
    void set_wait_policy(uint32_t retries, uint32_t budget_us);

    // Clears sticky DP/AP errors; a faulted access poisons every later transfer.
    HostStatus clear_errors();

    // --- debug port -------------------------------------------------------
    HostStatus read_dp(uint8_t address, uint32_t &value);
    HostStatus write_dp(uint8_t address, uint32_t value);
    HostStatus read_ap(uint8_t ap_index, uint8_t address, uint32_t &value);
    HostStatus write_ap(uint8_t ap_index, uint8_t address, uint32_t value);

    // --- core control -----------------------------------------------------
    // halt() waits until the core has actually stopped: the core retires the
    // current instruction first, and RAM is not safe to touch before that.
    HostStatus halt();
    HostStatus resume();
    HostStatus wait_halted(uint32_t timeout_ms);
    HostStatus is_halted(bool &halted);

    // pulse_reset_pin: true uses the nRESET line, false asks for SYSRESETREQ.
    HostStatus reset(bool pulse_reset_pin);

    // Resets the core and stops it on the reset vector before any application
    // code runs (DEMCR.VC_CORERESET). Used before flashing so an application
    // watchdog or pin configuration cannot interfere, even when nRESET is not
    // routed to the probe.
    HostStatus reset_and_halt(uint32_t timeout_ms = kDefaultHaltTimeoutMs);

    // Same as halt()/resume() but with C_MASKINTS, for running a flash routine:
    // a pending interrupt must not preempt it.
    HostStatus halt_masked();
    HostStatus resume_masked();

    HostStatus read_core_register(CoreReg reg, uint32_t &value);
    HostStatus write_core_register(CoreReg reg, uint32_t value);

    // --- target memory ----------------------------------------------------
    // The bulk calls stream through the MEM-AP with address auto increment, so
    // they cost two SWD transfers per word regardless of the length. TAR only
    // increments inside a 1 KiB window, so a longer block is split at every
    // boundary instead of wrapping around onto the words at its front.
    HostStatus read_memory32(uint32_t address, uint32_t &value);
    HostStatus write_memory32(uint32_t address, uint32_t value);
    HostStatus read_memory(uint32_t address, uint8_t *data, size_t size);
    HostStatus write_memory(uint32_t address, const uint8_t *data, size_t size);

private:
    uint8_t transfer(uint32_t request, uint32_t *data);
    uint8_t transfer_retry(uint32_t request, uint32_t *data);
    HostStatus to_status(uint8_t ack) const;
    // Programs DP SELECT when the AP number or register bank changes.
    HostStatus select_bank(uint8_t ap_index, uint8_t address);
    // CSW + TAR for a word burst starting at `address`.
    HostStatus prepare_word_access(uint32_t address);
    void invalidate();

    Probe &probe_;
    uint32_t idcode_ = 0;
    uint32_t select_ = kInvalidSelect;
    uint32_t wait_retries_ = kDefaultWaitRetries;
    uint32_t wait_budget_us_ = kDefaultWaitBudgetUs;
    uint32_t clock_hz_ = 0;
    SwdConfig swd_config_;
    bool clock_configured_ = false;
    bool probe_owned_ = false;
    bool connected_ = false;
};

} // namespace rtslink
