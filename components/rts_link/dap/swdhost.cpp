#include "swdhost.h"

#include <cstring>

#include "dap_protocol.h"
#include "debug_cm.h"

namespace rtslink {
namespace {

// A session always starts with the line reset / JTAG-to-SWD / line reset
// sequence: a target that is still in JTAG state, or that was left confused by a
// previous debugger, answers nothing until it sees it.
constexpr uint8_t kJtagToSwd[2] = {0x9E, 0xE7};
constexpr uint8_t kLineReset[7] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
constexpr uint8_t kIdle[1] = {0x00};
constexpr uint32_t kLineResetBits = 56;
constexpr uint32_t kJtagToSwdBits = 16;
constexpr uint32_t kIdleBits = 8;

// Power domain request is best effort: some Cortex-M0+ parts do not implement
// the acknowledge bits at all, yet the AP is usable.
constexpr int kPowerUpPolls = 20;

// Register transfers latch through DCRDR; S_REGRDY says when the value is there.
constexpr int kRegisterPolls = 100;

// After S_HALT the core may still be finishing a bus access. Give it a moment
// before the caller starts writing RAM.
constexpr uint32_t kHaltSettleUs = 200;

inline uint32_t le32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// A MEM-AP increments only TAR bits [9:2], so a burst that reaches the end of
// its 1 KiB window wraps back to the window start instead of moving on. Such a
// burst has to be restarted at every boundary, otherwise the words beyond it
// silently overwrite the words at the front of the block.
constexpr uint32_t kApWindowSize = 0x400u;

inline size_t words_to_window_end(uint32_t address, size_t size)
{
    const uint32_t to_boundary =
        (kApWindowSize - (address & (kApWindowSize - 1u))) / 4u;
    const uint32_t available = static_cast<uint32_t>(size / 4u);
    return (to_boundary < available) ? to_boundary : available;
}

inline uint32_t ap_request(uint8_t address, bool read)
{
    return DAP_TRANSFER_APnDP | static_cast<uint32_t>(address & 0x0Cu) |
           (read ? DAP_TRANSFER_RnW : 0u);
}

} // namespace

SwdHost::SwdHost(Probe &probe) : probe_(probe)
{
}

SwdHost::~SwdHost()
{
    disconnect();
}

void SwdHost::invalidate()
{
    select_ = kInvalidSelect;
}

HostStatus SwdHost::set_clock(uint32_t hz)
{
    if (hz == 0) {
        return HostStatus::InvalidArgument;
    }
    clock_hz_ = hz;
    clock_configured_ = true;
    if (probe_owned_) {
        probe_.set_clock(hz);
    }
    return HostStatus::Ok;
}

HostStatus SwdHost::set_swd_config(const SwdConfig &config)
{
    swd_config_ = config;
    if (probe_owned_) {
        probe_.set_swd_config(swd_config_);
    }
    return HostStatus::Ok;
}

void SwdHost::set_wait_policy(uint32_t retries, uint32_t budget_us)
{
    wait_retries_ = retries;
    wait_budget_us_ = budget_us;
}

HostStatus SwdHost::connect()
{
    if (probe_owned_ || !probe_.try_acquire(this)) {
        return HostStatus::Busy;
    }
    probe_owned_ = true;
    connected_ = false;
    idcode_ = 0;
    invalidate();

    if (!probe_.init(this, true)) {
        probe_.deinit(this);
        probe_.release(this);
        probe_owned_ = false;
        return HostStatus::NotInitialized;
    }
    if (clock_configured_) {
        probe_.set_clock(clock_hz_);
    }
    probe_.set_swd_config(swd_config_);

    probe_.swj_sequence(kLineResetBits, kLineReset);
    probe_.swj_sequence(kJtagToSwdBits, kJtagToSwd);
    probe_.swj_sequence(kLineResetBits, kLineReset);
    probe_.swj_sequence(kIdleBits, kIdle);

    uint32_t idcode = 0;
    HostStatus status = read_dp(DP_IDCODE, idcode);
    if (status != HostStatus::Ok) {
        disconnect();
        return HostStatus::NoTarget;
    }
    if ((idcode == 0) || (idcode == 0xFFFFFFFFu)) {
        disconnect();
        return HostStatus::NoTarget;
    }
    idcode_ = idcode;

    // Best effort: ask for the debug and system power domains, then give them a
    // few transfers to acknowledge.
    write_dp(DP_CTRL_STAT, cm::kCtrlStatPowerUpRequest);
    for (int polls = 0; polls < kPowerUpPolls; ++polls) {
        uint32_t ctrl_stat = 0;
        if (read_dp(DP_CTRL_STAT, ctrl_stat) != HostStatus::Ok) {
            break;
        }
        if ((ctrl_stat & cm::kCtrlStatPowerUpAck) == cm::kCtrlStatPowerUpAck) {
            break;
        }
    }

    // A previous session may have left sticky faults behind, and they would be
    // reported against our first real access.
    clear_errors();

    connected_ = true;
    return HostStatus::Ok;
}

void SwdHost::disconnect()
{
    if (probe_owned_) {
        probe_.deinit(this);
        probe_.release(this);
        probe_owned_ = false;
    }
    invalidate();
    connected_ = false;
}

HostStatus SwdHost::to_status(uint8_t ack) const
{
    if (ack == DAP_TRANSFER_OK) {
        return HostStatus::Ok;
    }
    if (ack == DAP_TRANSFER_WAIT) {
        return HostStatus::TransferWait;
    }
    if (ack == DAP_TRANSFER_FAULT) {
        return HostStatus::TransferFault;
    }
    return HostStatus::TransferError;
}

uint8_t SwdHost::transfer(uint32_t request, uint32_t *data)
{
    return probe_.swd_transfer(request, data);
}

uint8_t SwdHost::transfer_retry(uint32_t request, uint32_t *data)
{
    uint8_t ack = transfer(request, data);
    if (ack != DAP_TRANSFER_WAIT) {
        return ack;
    }

    // A target stalls its AHB bus while its flash controller is busy; that can
    // last much longer than any fixed retry count, so both a count and a
    // wall-clock budget have to run out before WAIT is reported as a failure.
    const uint32_t budget =
        (wait_budget_us_ / 1000u) + ((wait_budget_us_ % 1000u) != 0u);
    const uint32_t start = probe_.time_tick_ms();
    uint32_t retries = wait_retries_;

    for (;;) {
        ack = transfer(request, data);
        if (ack != DAP_TRANSFER_WAIT) {
            return ack;
        }
        if (retries != 0) {
            --retries;
        } else if (static_cast<uint32_t>(probe_.time_tick_ms() - start) >= budget) {
            return ack;
        }
    }
}

HostStatus SwdHost::read_dp(uint8_t address, uint32_t &value)
{
    if (!probe_owned_) {
        return HostStatus::NotInitialized;
    }
    const uint8_t ack =
        transfer_retry(static_cast<uint32_t>(address & 0x0Cu) | DAP_TRANSFER_RnW, &value);
    if (ack == DAP_TRANSFER_OK) {
        return HostStatus::Ok;
    }
    // A protocol error can leave the DP with a different bank selected.
    invalidate();
    return to_status(ack);
}

HostStatus SwdHost::write_dp(uint8_t address, uint32_t value)
{
    if (!probe_owned_) {
        return HostStatus::NotInitialized;
    }
    const uint8_t offset = static_cast<uint8_t>(address & 0x0Cu);
    if ((offset == DP_SELECT) && (select_ == value)) {
        return HostStatus::Ok;
    }

    const uint8_t ack = transfer_retry(static_cast<uint32_t>(offset), &value);
    if (ack != DAP_TRANSFER_OK) {
        invalidate();
        return to_status(ack);
    }
    if (offset == DP_SELECT) {
        select_ = value;
    }
    return HostStatus::Ok;
}

HostStatus SwdHost::select_bank(uint8_t ap_index, uint8_t address)
{
    // SELECT carries the AP number and the register bank, which are bits [7:4]
    // of the register address; without the bank the access lands elsewhere.
    const uint32_t select =
        (static_cast<uint32_t>(ap_index) << 24) | static_cast<uint32_t>(address & 0xF0u);
    return write_dp(DP_SELECT, select);
}

HostStatus SwdHost::read_ap(uint8_t ap_index, uint8_t address, uint32_t &value)
{
    HostStatus status = select_bank(ap_index, address);
    if (status != HostStatus::Ok) {
        return status;
    }

    uint32_t discarded = 0;
    const uint8_t ack = transfer_retry(ap_request(address, true), &discarded);
    if (ack != DAP_TRANSFER_OK) {
        // A protocol error can leave the DP with another bank selected.
        invalidate();
        return to_status(ack);
    }
    // AP reads are pipelined: the value shows up in RDBUFF, not in the data
    // phase of the read itself.
    return read_dp(DP_RDBUFF, value);
}

HostStatus SwdHost::write_ap(uint8_t ap_index, uint8_t address, uint32_t value)
{
    HostStatus status = select_bank(ap_index, address);
    if (status != HostStatus::Ok) {
        return status;
    }

    uint32_t payload = value;
    const uint8_t ack = transfer_retry(ap_request(address, false), &payload);
    if (ack != DAP_TRANSFER_OK) {
        invalidate();
        return to_status(ack);
    }

    // AP writes are posted: they only complete on the next transfer, and a fault
    // would surface one command later against an unrelated register. Retire it
    // now by reading RDBUFF.
    uint32_t discarded = 0;
    return read_dp(DP_RDBUFF, discarded);
}

HostStatus SwdHost::clear_errors()
{
    invalidate();
    return write_dp(DP_ABORT, cm::kAbortClearAll);
}

HostStatus SwdHost::prepare_word_access(uint32_t address)
{
    HostStatus status = write_ap(0, cm::kApCsw, cm::kCswWordAccess);
    if (status != HostStatus::Ok) {
        return status;
    }
    return write_ap(0, cm::kApTar, address);
}

HostStatus SwdHost::read_memory32(uint32_t address, uint32_t &value)
{
    const HostStatus status = prepare_word_access(address);
    if (status != HostStatus::Ok) {
        return status;
    }
    return read_ap(0, cm::kApDrw, value);
}

HostStatus SwdHost::write_memory32(uint32_t address, uint32_t value)
{
    const HostStatus status = prepare_word_access(address);
    if (status != HostStatus::Ok) {
        return status;
    }
    return write_ap(0, cm::kApDrw, value);
}

HostStatus SwdHost::is_halted(bool &halted)
{
    uint32_t hcsr = 0;
    const HostStatus status = read_memory32(cm::kDhcsrAddress, hcsr);
    halted = (status == HostStatus::Ok) && ((hcsr & cm::kDhcsrHalted) != 0);
    return status;
}

HostStatus SwdHost::wait_halted(uint32_t timeout_ms)
{
    if (!probe_owned_) {
        return HostStatus::NotInitialized;
    }
    const uint32_t budget = timeout_ms;
    const uint32_t start = probe_.time_tick_ms();

    for (;;) {
        bool halted = false;
        const HostStatus status = is_halted(halted);
        if (status != HostStatus::Ok) {
            return status;
        }
        if (halted) {
            probe_.delay_us(kHaltSettleUs);
            return HostStatus::Ok;
        }
        if (static_cast<uint32_t>(probe_.time_tick_ms() - start) >= budget) {
            return HostStatus::NotHalted;
        }
    }
}

HostStatus SwdHost::halt()
{
    const HostStatus status =
        write_memory32(cm::kDhcsrAddress, cm::kDhcsrHaltRequest);
    if (status != HostStatus::Ok) {
        return status;
    }
    return wait_halted(kDefaultHaltTimeoutMs);
}

HostStatus SwdHost::resume()
{
    return write_memory32(cm::kDhcsrAddress, cm::kDhcsrRunRequest);
}

HostStatus SwdHost::halt_masked()
{
    const HostStatus status =
        write_memory32(cm::kDhcsrAddress, cm::kDhcsrHaltRequestMasked);
    if (status != HostStatus::Ok) {
        return status;
    }
    return wait_halted(kDefaultHaltTimeoutMs);
}

HostStatus SwdHost::resume_masked()
{
    return write_memory32(cm::kDhcsrAddress, cm::kDhcsrRunRequestMasked);
}

HostStatus SwdHost::reset(bool pulse_reset_pin)
{
    if (!probe_owned_) {
        return HostStatus::NotInitialized;
    }
    if (pulse_reset_pin && probe_.has_reset_pin()) {
        probe_.reset_target();
    } else {
        // No reset line on this board: fall back to SYSRESETREQ so callers
        // still get a real reset instead of a silent no-op.
        const HostStatus status =
            write_memory32(cm::kAircrAddress, cm::kAircrSystemReset);
        if (status != HostStatus::Ok) {
            return status;
        }
    }
    // Both resets can push the DP back to APSEL 0 / bank 0.
    invalidate();
    return HostStatus::Ok;
}

HostStatus SwdHost::reset_and_halt(uint32_t timeout_ms)
{
    if (!probe_owned_) {
        return HostStatus::NotInitialized;
    }

    // Make sure C_DEBUGEN is set and the core is stopped before changing the
    // debug registers.
    HostStatus status = halt();
    if (status != HostStatus::Ok) {
        return status;
    }

    uint32_t demcr = 0;
    status = read_memory32(cm::kDemcrAddress, demcr);
    if (status != HostStatus::Ok) {
        return status;
    }
    const uint32_t saved_demcr = demcr;
    status = write_memory32(cm::kDemcrAddress, saved_demcr | cm::kDemcrVcCoreReset);
    if (status != HostStatus::Ok) {
        return status;
    }

    // Trigger SYSRESETREQ. The write itself may be cut short by the reset, so
    // its status is not authoritative; the halt check below is.
    (void)write_memory32(cm::kAircrAddress, cm::kAircrSystemReset);
    invalidate();

    status = wait_halted(timeout_ms);
    if (status != HostStatus::Ok) {
        // Best effort: drop the vector catch and sticky errors so the caller
        // can still disconnect cleanly.
        clear_errors();
        (void)write_memory32(cm::kDemcrAddress, saved_demcr);
        return status;
    }

    status = write_memory32(cm::kDemcrAddress, saved_demcr);
    if (status != HostStatus::Ok) {
        return status;
    }
    invalidate();
    return HostStatus::Ok;
}

HostStatus SwdHost::read_core_register(CoreReg reg, uint32_t &value)
{
    HostStatus status =
        write_memory32(cm::kDcrsrAddress, static_cast<uint32_t>(reg));
    if (status != HostStatus::Ok) {
        return status;
    }

    for (int polls = 0; polls < kRegisterPolls; ++polls) {
        uint32_t hcsr = 0;
        status = read_memory32(cm::kDhcsrAddress, hcsr);
        if (status != HostStatus::Ok) {
            return status;
        }
        if ((hcsr & cm::kDhcsrRegisterReady) != 0) {
            return read_memory32(cm::kDcrdrAddress, value);
        }
    }
    return HostStatus::TransferWait;
}

HostStatus SwdHost::write_core_register(CoreReg reg, uint32_t value)
{
    HostStatus status = write_memory32(cm::kDcrdrAddress, value);
    if (status != HostStatus::Ok) {
        return status;
    }
    status = write_memory32(cm::kDcrsrAddress,
                            static_cast<uint32_t>(reg) | cm::kDcrsrWrite);
    if (status != HostStatus::Ok) {
        return status;
    }

    for (int polls = 0; polls < kRegisterPolls; ++polls) {
        uint32_t hcsr = 0;
        status = read_memory32(cm::kDhcsrAddress, hcsr);
        if (status != HostStatus::Ok) {
            return status;
        }
        if ((hcsr & cm::kDhcsrRegisterReady) != 0) {
            return HostStatus::Ok;
        }
    }
    return HostStatus::TransferWait;
}

HostStatus SwdHost::read_memory(uint32_t address, uint8_t *data, size_t size)
{
    if ((data == nullptr) && (size != 0)) {
        return HostStatus::InvalidArgument;
    }
    if (!probe_owned_) {
        return HostStatus::NotInitialized;
    }

    // Bytes in front of the first word boundary come from one aligned read.
    if (((address & 3u) != 0u) && (size != 0)) {
        uint32_t value = 0;
        HostStatus status = read_memory32(address & ~3u, value);
        if (status != HostStatus::Ok) {
            return status;
        }
        uint32_t shift = (address & 3u) * 8u;
        while ((size != 0) && (shift < 32u)) {
            *data++ = static_cast<uint8_t>(value >> shift);
            --size;
            ++address;
            shift += 8;
        }
    }

    if (size >= 4) {
        while (size >= 4) {
            const size_t words = words_to_window_end(address, size);
            const HostStatus status = prepare_word_access(address);
            if (status != HostStatus::Ok) {
                return status;
            }

            for (size_t i = 0; i < words; ++i) {
                uint32_t discarded = 0;
                const uint8_t ack = transfer_retry(ap_request(cm::kApDrw, true), &discarded);
                if (ack != DAP_TRANSFER_OK) {
                    invalidate();
                    return to_status(ack);
                }
                uint32_t value = 0;
                const HostStatus read = read_dp(DP_RDBUFF, value);
                if (read != HostStatus::Ok) {
                    return read;
                }
                data[0] = static_cast<uint8_t>(value);
                data[1] = static_cast<uint8_t>(value >> 8);
                data[2] = static_cast<uint8_t>(value >> 16);
                data[3] = static_cast<uint8_t>(value >> 24);
                data += 4;
                address += 4;
                size -= 4;
            }
        }
    }

    if (size != 0) {
        uint32_t value = 0;
        const HostStatus status = read_memory32(address, value);
        if (status != HostStatus::Ok) {
            return status;
        }
        for (size_t i = 0; i < size; ++i) {
            data[i] = static_cast<uint8_t>(value >> (i * 8));
        }
    }
    return HostStatus::Ok;
}

HostStatus SwdHost::write_memory(uint32_t address, const uint8_t *data, size_t size)
{
    if ((data == nullptr) && (size != 0)) {
        return HostStatus::InvalidArgument;
    }
    if (!probe_owned_) {
        return HostStatus::NotInitialized;
    }

    // Leading partial word: keep the bytes that are already there.
    if (((address & 3u) != 0u) && (size != 0)) {
        const uint32_t aligned = address & ~3u;
        uint32_t value = 0;
        HostStatus status = read_memory32(aligned, value);
        if (status != HostStatus::Ok) {
            return status;
        }
        uint32_t shift = (address & 3u) * 8u;
        while ((size != 0) && (shift < 32u)) {
            value = (value & ~(0xFFu << shift)) | (static_cast<uint32_t>(*data) << shift);
            ++data;
            --size;
            ++address;
            shift += 8;
        }
        status = write_memory32(aligned, value);
        if (status != HostStatus::Ok) {
            return status;
        }
    }

    if (size >= 4) {
        while (size >= 4) {
            const size_t words = words_to_window_end(address, size);
            const HostStatus status = prepare_word_access(address);
            if (status != HostStatus::Ok) {
                return status;
            }

            for (size_t i = 0; i < words; ++i) {
                uint32_t value = le32(data);
                const uint8_t ack = transfer_retry(ap_request(cm::kApDrw, false), &value);
                if (ack != DAP_TRANSFER_OK) {
                    invalidate();
                    return to_status(ack);
                }
                data += 4;
                address += 4;
                size -= 4;
            }

            // Retire the posted writes; a fault would be reported here.
            uint32_t discarded = 0;
            const HostStatus retired = read_dp(DP_RDBUFF, discarded);
            if (retired != HostStatus::Ok) {
                return retired;
            }
        }
    }

    if (size != 0) {
        uint32_t value = 0;
        HostStatus status = read_memory32(address, value);
        if (status != HostStatus::Ok) {
            return status;
        }
        for (size_t i = 0; i < size; ++i) {
            value = (value & ~(0xFFu << (i * 8))) | (static_cast<uint32_t>(data[i]) << (i * 8));
        }
        status = write_memory32(address, value);
        if (status != HostStatus::Ok) {
            return status;
        }
    }
    return HostStatus::Ok;
}

} // namespace rtslink
