#pragma once

// Simulated SWD target for host-side unit tests.
//
// It implements rtslink::Probe, so SwdHost runs against it unchanged: the only
// thing replaced is the wire. The model is deliberately small but faithful where
// it matters for the host layer:
//
//   * DP registers (IDCODE/ABORT, CTRL/STAT, SELECT, RDBUFF)
//   * one MEM-AP with CSW (size + auto increment), TAR and DRW, plus AP IDR
//   * the CoreDebug registers that live in "memory" (DHCSR/DCRSR/DCRDR/AIRCR)
//   * pipelined AP reads (the value of a read shows up in RDBUFF)
//   * fault / WAIT / "no target" injection
//
// It also counts what the host did, so the tests can assert on protocol details
// (how often SELECT or CSW was written, whether the core really waited, ...).

#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "dap_protocol.h"
#include "debug_cm.h"
#include "probe.h"

namespace rsttest {

class FakeSwdTarget : public rtslink::Probe {
public:
    static constexpr uint32_t kDefaultIdcode = 0x0BC11477u; // Cortex-M0+ DP
    static constexpr uint32_t kApIdr = 0x04770031u;         // AHB-AP, APv1

    // --- test controls ----------------------------------------------------
    void set_idcode(uint32_t idcode) { idcode_ = idcode; }
    /** Answer this many upcoming transfers with WAIT. */
    void set_wait_transfers(uint32_t count) { wait_left_ = count; }
    /** Every transfer answers with ACK 0, like a target that is not there. */
    void set_silent(bool silent) { silent_ = silent; }
    /** The next AP access fails with FAULT. */
    void fault_next_ap_access() { fault_next_ap_ = true; }
    /** The core takes this many DHCSR reads to stop. */
    void set_halt_polls(uint32_t polls) { halt_polls_ = polls; }
    /** The core never stops, whatever is written to DHCSR. */
    void set_halt_blocked(bool blocked) { halt_blocked_ = blocked; }
    void set_power_ack(bool ack) { power_ack_ = ack; }
    void set_sticky_error(bool set) { sticky_error_ = set; }
    void set_init_succeeds(bool value) { init_succeeds_ = value; }
    void set_has_reset_pin(bool value) { has_reset_pin_ = value; }
    void set_read_bits(const std::vector<uint8_t> &bits)
    {
        rx_bits_ = bits;
        rx_bit_index_ = 0;
        manual_read_ = true;
    }

    // --- observations -----------------------------------------------------
    uint32_t dp_select_writes() const { return dp_select_writes_; }
    uint32_t csw_writes() const { return csw_writes_; }
    uint32_t tar_writes() const { return tar_writes_; }
    uint32_t rdbuff_reads() const { return rdbuff_reads_; }
    uint32_t transfers() const { return transfers_; }
    uint32_t line_reset_bits() const { return line_reset_bits_; }
    uint32_t switch_bits() const { return switch_bits_; }
    bool switch_was_jtag_to_swd() const { return switch_was_jtag_to_swd_; }
    uint32_t delay_calls() const { return delay_calls_; }
    uint32_t system_reset_requests() const { return system_reset_requests_; }
    uint32_t reset_pin_pulses() const { return reset_pin_pulses_; }
    uint32_t dp_select() const { return dp_select_; }
    uint32_t csw() const { return csw_; }
    bool sticky_error() const { return sticky_error_; }
    bool halted() const { return halted_; }
    uint32_t init_calls() const { return init_calls_; }
    uint32_t deinit_calls() const { return deinit_calls_; }
    uint32_t clock_hz() const { return clock_hz_; }
    bool swclk_level() const { return swclk_high_; }
    bool swdio_output() const { return swdio_output_; }
    bool swdio_level() const { return swdio_level_; }
    bool nreset_level() const { return nreset_level_; }
    const rtslink::SwdConfig &swd_config() const { return rtslink::Probe::swd_config(); }

    // --- target memory ----------------------------------------------------
    uint32_t word(uint32_t address) const
    {
        const auto it = words_.find(address & ~3u);
        return (it == words_.end()) ? 0u : it->second;
    }
    void set_word(uint32_t address, uint32_t value) { words_[address & ~3u] = value; }

    // --- Probe interface --------------------------------------------------
    bool init_impl() override
    {
        ++init_calls_;
        return init_succeeds_;
    }

    void deinit_impl() override { ++deinit_calls_; }

    void set_clock(uint32_t hz) override { clock_hz_ = hz; }

    void swclk_write(bool high) override
    {
        if (high && !swclk_high_ && swdio_output_) {
            const uint8_t bit = swdio_level_ ? 1u : 0u;
            if (pending_write_payload_) {
                tx_bits_.push_back(bit);
                if (tx_bits_.size() == 33) {
                    uint32_t value = 0;
                    uint32_t parity = 0;
                    for (uint32_t i = 0; i < 32; ++i) {
                        value |= static_cast<uint32_t>(tx_bits_[i]) << i;
                        parity += tx_bits_[i];
                    }
                    if (((parity ^ tx_bits_[32]) & 1u) == 0) {
                        access_pending_write(value);
                    }
                    tx_bits_.clear();
                    pending_write_payload_ = false;
                }
            } else {
                tx_bits_.push_back(bit);
                if (tx_bits_.size() > 64) {
                    tx_bits_.erase(tx_bits_.begin());
                }
            }
            rolling_bits_ = static_cast<uint16_t>((rolling_bits_ >> 1) | (bit << 15));
            if (rolling_bits_ == 0xE79E) {
                switch_bits_ += 16;
                switch_was_jtag_to_swd_ = true;
            }
            if (bit != 0) {
                ++high_run_;
            } else {
                if (high_run_ >= 50) {
                    line_reset_bits_ += high_run_;
                }
                high_run_ = 0;
            }
        }
        swclk_high_ = high;
    }

    void swdio_write(bool high) override { swdio_level_ = high; }
    void swdio_set_output(bool enabled) override
    {
        if (swdio_output_ && !enabled) {
            if (high_run_ >= 50) {
                line_reset_bits_ += high_run_;
            }
            high_run_ = 0;
            if (!manual_read_) {
                begin_transfer();
            }
        }
        swdio_output_ = enabled;
    }

    bool swdio_read() override
    {
        if (rx_bit_index_ >= rx_bits_.size()) {
            manual_read_ = false;
            return true;
        }
        const bool bit = rx_bits_[rx_bit_index_++] != 0;
        if (rx_bit_index_ == rx_bits_.size()) {
            manual_read_ = false;
        }
        return bit;
    }

    void delay_clock() override {}

    void write_nreset(bool high) override { nreset_level_ = high; }

    uint8_t read_pins() override { return 0; }

    void reset_target() override { ++reset_pin_pulses_; }

    bool has_reset_pin() const override { return has_reset_pin_; }

    void delay_us(uint32_t us) override
    {
        ++delay_calls_;
        delays_us_ += us;
    }

    uint32_t time_tick_ms() override { return transfers_ + 1u; }

private:
    void begin_transfer()
    {
        if (tx_bits_.size() < 8) {
            tx_bits_.clear();
            rx_bits_.clear();
            rx_bit_index_ = 0;
            return;
        }

        const size_t start = tx_bits_.size() - 8;
        uint32_t packet = 0;
        for (uint32_t i = 0; i < 8; ++i) {
            packet |= static_cast<uint32_t>(tx_bits_[start + i]) << i;
        }
        tx_bits_.clear();
        rx_bits_.clear();
        rx_bit_index_ = 0;

        const uint32_t request = (packet >> 1) & 0x0Fu;
        const uint32_t request_parity =
            ((request >> 0) & 1u) + ((request >> 1) & 1u) +
            ((request >> 2) & 1u) + ((request >> 3) & 1u);
        if ((packet & 1u) == 0 || ((packet >> 6) & 1u) != 0 ||
            ((packet >> 7) & 1u) == 0 || ((packet >> 5) & 1u) != (request_parity & 1u)) {
            return;
        }

        ++transfers_;
        const bool is_ap = (request & rtslink::DAP_TRANSFER_APnDP) != 0;
        const bool is_read = (request & rtslink::DAP_TRANSFER_RnW) != 0;
        const uint8_t offset = static_cast<uint8_t>(request & 0x0Cu);
        uint32_t value = 0;
        uint8_t ack = rtslink::DAP_TRANSFER_OK;
        if (silent_) {
            ack = 0;
        } else if (wait_left_ != 0) {
            --wait_left_;
            ack = rtslink::DAP_TRANSFER_WAIT;
        } else if (is_ap && fault_next_ap_) {
            fault_next_ap_ = false;
            sticky_error_ = true;
            ack = rtslink::DAP_TRANSFER_FAULT;
        } else if (is_read) {
            ack = is_ap ? access_ap(offset, true, &value) : access_dp(offset, true, &value);
        } else {
            pending_write_request_ = request;
            pending_write_payload_ = true;
        }

        for (uint32_t i = 0; i < 3; ++i) {
            rx_bits_.push_back(static_cast<uint8_t>((ack >> i) & 1u));
        }
        if (ack == rtslink::DAP_TRANSFER_OK && is_read) {
            uint32_t parity = 0;
            for (uint32_t i = 0; i < 32; ++i) {
                const uint8_t bit = static_cast<uint8_t>((value >> i) & 1u);
                rx_bits_.push_back(bit);
                parity += bit;
            }
            rx_bits_.push_back(static_cast<uint8_t>(parity & 1u));
        }
    }

    void access_pending_write(uint32_t value)
    {
        const bool is_ap = (pending_write_request_ & rtslink::DAP_TRANSFER_APnDP) != 0;
        const uint8_t offset = static_cast<uint8_t>(pending_write_request_ & 0x0Cu);
        if (is_ap) {
            access_ap(offset, false, &value);
        } else {
            access_dp(offset, false, &value);
        }
    }

    uint8_t access_dp(uint8_t offset, bool is_read, uint32_t *data)
    {
        const uint32_t value = (is_read || (data == nullptr)) ? 0u : *data;
        switch (offset) {
        case 0x00: // IDCODE on read, ABORT on write
            if (is_read) {
                if (data != nullptr) *data = idcode_;
            } else if ((value & rtslink::cm::kAbortClearAll) ==
                       rtslink::cm::kAbortClearAll) {
                sticky_error_ = false;
            }
            return rtslink::DAP_TRANSFER_OK;
        case 0x04: // CTRL/STAT
            if (is_read) {
                uint32_t status = power_ack_ ? rtslink::cm::kCtrlStatPowerUpAck : 0u;
                if (sticky_error_) {
                    status |= rtslink::cm::kCtrlStatStickyError;
                }
                if (data != nullptr) *data = status;
            }
            return rtslink::DAP_TRANSFER_OK;
        case 0x08: // SELECT
            if (is_read) {
                if (data != nullptr) *data = dp_select_;
            } else {
                dp_select_ = value;
                ++dp_select_writes_;
            }
            return rtslink::DAP_TRANSFER_OK;
        case 0x0C: // RDBUFF
            if (is_read) {
                ++rdbuff_reads_;
                if (data != nullptr) *data = rdbuff_;
            }
            return rtslink::DAP_TRANSFER_OK;
        default:
            return rtslink::DAP_TRANSFER_ERROR;
        }
    }

    uint8_t access_ap(uint8_t offset, bool is_read, uint32_t *data)
    {
        if ((dp_select_ >> 24) != 0) {
            return rtslink::DAP_TRANSFER_FAULT; // only APSEL 0 exists here
        }
        if (fault_next_ap_) {
            fault_next_ap_ = false;
            sticky_error_ = true;
            return rtslink::DAP_TRANSFER_FAULT;
        }

        const uint32_t bank = dp_select_ & rtslink::cm::kSelectApBankMask;
        const uint32_t value = (is_read || (data == nullptr)) ? 0u : *data;
        uint32_t read_value = 0;
        uint8_t ack = rtslink::DAP_TRANSFER_OK;

        if (bank == 0xF0u) {
            if ((offset == 0x0Cu) && is_read) {
                read_value = kApIdr;
            } else {
                ack = rtslink::DAP_TRANSFER_FAULT;
            }
        } else if (bank != 0) {
            ack = rtslink::DAP_TRANSFER_FAULT;
        } else {
            switch (offset) {
            case 0x00: // CSW
                if (is_read) {
                    read_value = csw_;
                } else {
                    csw_ = value;
                    ++csw_writes_;
                }
                break;
            case 0x04: // TAR
                if (is_read) {
                    read_value = tar_;
                } else {
                    tar_ = value;
                    ++tar_writes_;
                }
                break;
            case 0x0C: { // DRW
                const bool increment =
                    (csw_ & rtslink::cm::kCswAddressIncrementSingle) != 0;
                if (is_read) {
                    read_value = read_target_word(tar_);
                    if (increment) {
                        tar_ = increment_tar(tar_);
                    }
                } else {
                    write_target_word(tar_, value);
                    if (increment) {
                        tar_ = increment_tar(tar_);
                    }
                    ++ap_writes_;
                }
                break;
            }
            default:
                ack = rtslink::DAP_TRANSFER_FAULT;
                break;
            }
        }

        if ((ack == rtslink::DAP_TRANSFER_OK) && is_read) {
            // AP reads are pipelined: the data phase carries the *previous*
            // result, the new one is latched in RDBUFF for the next read.
            if (data != nullptr) {
                *data = rdbuff_;
            }
            rdbuff_ = read_value;
        }
        return ack;
    }

    // A MEM-AP auto-increments only TAR bits [9:2]: a burst that runs past the
    // end of its 1 KiB window wraps back to the start of that window.
    static uint32_t increment_tar(uint32_t tar)
    {
        return (tar & ~0x3FFu) | ((tar + 4u) & 0x3FFu);
    }

    // Everything the debug logic sees lives in "memory", like on a real Cortex-M,
    // where DHCSR/DCRSR/DCRDR are ordinary addresses in the SCS.
    uint32_t read_target_word(uint32_t address)
    {
        switch (address) {
        case rtslink::cm::kCpuidAddress:
            return 0x410CC601u; // Cortex-M0+ r0p1
        case rtslink::cm::kDhcsrAddress: {
            if ((halt_polls_left_ != 0) && (--halt_polls_left_ == 0) && !halt_blocked_) {
                halted_ = true;
            }
            uint32_t value = hcsr_control_ & 0xFFFFu;
            if (halted_) value |= rtslink::cm::kDhcsrHalted;
            if (reg_ready_) value |= rtslink::cm::kDhcsrRegisterReady;
            return value;
        }
        case rtslink::cm::kDcrsrAddress:
            return dcrsr_;
        case rtslink::cm::kDcrdrAddress:
            return dcrdr_;
        default: {
            const auto it = words_.find(address & ~3u);
            return (it == words_.end()) ? 0u : it->second;
        }
        }
    }

    void write_target_word(uint32_t address, uint32_t value)
    {
        switch (address) {
        case rtslink::cm::kDhcsrAddress: {
            hcsr_control_ = value & 0xFFFFu;
            reg_ready_ = false;
            if ((value & rtslink::cm::kDhcsrHalt) != 0) {
                if (halt_blocked_) {
                    halted_ = false;
                } else if (halt_polls_ == 0) {
                    halted_ = true;
                } else {
                    halt_polls_left_ = halt_polls_;
                }
            } else {
                halted_ = false; // run request
            }
            return;
        }
        case rtslink::cm::kDcrsrAddress: {
            dcrsr_ = value;
            const uint32_t regsel = value & rtslink::cm::kDcrsrRegisterMask;
            const size_t index = (regsel < core_regs_.size()) ? regsel : 0;
            if ((value & rtslink::cm::kDcrsrWrite) != 0) {
                core_regs_[index] = dcrdr_;
            } else {
                dcrdr_ = core_regs_[index];
            }
            reg_ready_ = true;
            return;
        }
        case rtslink::cm::kDcrdrAddress:
            dcrdr_ = value;
            return;
        case rtslink::cm::kAircrAddress:
            if (((value >> 16) == 0x05FAu) && ((value & 4u) != 0)) {
                ++system_reset_requests_;
                const uint32_t demcr = word(rtslink::cm::kDemcrAddress);
                if ((demcr & rtslink::cm::kDemcrVcCoreReset) != 0) {
                    halted_ = true;
                }
            }
            return;
        default:
            words_[address & ~3u] = value;
            return;
        }
    }

    // Wire state
    uint32_t idcode_ = kDefaultIdcode;
    bool silent_ = false;
    bool init_succeeds_ = true;
    bool has_reset_pin_ = true;
    uint32_t clock_hz_ = 0;
    bool swclk_high_ = false;
    bool swdio_output_ = true;
    bool swdio_level_ = true;
    bool nreset_level_ = true;
    bool manual_read_ = false;
    bool pending_write_payload_ = false;
    uint32_t pending_write_request_ = 0;
    uint32_t high_run_ = 0;
    uint16_t rolling_bits_ = 0;
    std::vector<uint8_t> tx_bits_;
    std::vector<uint8_t> rx_bits_;
    size_t rx_bit_index_ = 0;

    // DP / AP state
    uint32_t dp_select_ = 0;
    uint32_t rdbuff_ = 0;
    uint32_t csw_ = 0;
    uint32_t tar_ = 0;
    bool sticky_error_ = false;
    bool power_ack_ = true;
    bool fault_next_ap_ = false;
    uint32_t wait_left_ = 0;

    // Core state
    bool halted_ = false;
    bool halt_blocked_ = false;
    uint32_t halt_polls_ = 0;
    uint32_t halt_polls_left_ = 0;
    uint32_t hcsr_control_ = 0;
    uint32_t dcrsr_ = 0;
    uint32_t dcrdr_ = 0;
    bool reg_ready_ = false;
    std::vector<uint32_t> core_regs_ = std::vector<uint32_t>(19, 0);
    uint32_t system_reset_requests_ = 0;
    uint32_t reset_pin_pulses_ = 0;

    // Memory
    std::unordered_map<uint32_t, uint32_t> words_;

    // Observations
    uint32_t transfers_ = 0;
    uint32_t dp_select_writes_ = 0;
    uint32_t csw_writes_ = 0;
    uint32_t tar_writes_ = 0;
    uint32_t rdbuff_reads_ = 0;
    uint32_t ap_writes_ = 0;
    uint32_t line_reset_bits_ = 0;
    uint32_t switch_bits_ = 0;
    bool switch_was_jtag_to_swd_ = false;
    uint32_t init_calls_ = 0;
    uint32_t deinit_calls_ = 0;
    uint32_t delay_calls_ = 0;
    uint32_t delays_us_ = 0;
};

} // namespace rsttest
