#include "probe.h"

#include "dap_protocol.h"

namespace rtslink {
namespace {

void clock_cycle(Probe &probe)
{
    probe.swclk_write(false);
    probe.delay_clock();
    probe.swclk_write(true);
    probe.delay_clock();
}

void write_bit(Probe &probe, uint32_t bit)
{
    probe.swdio_write((bit & 1u) != 0);
    probe.swclk_write(false);
    probe.delay_clock();
    probe.swclk_write(true);
    probe.delay_clock();
}

uint32_t read_bit(Probe &probe)
{
    probe.swclk_write(false);
    probe.delay_clock();
    const uint32_t bit = probe.swdio_read() ? 1u : 0u;
    probe.swclk_write(true);
    probe.delay_clock();
    return bit;
}

} // namespace

bool Probe::try_acquire(const void *owner) noexcept
{
    if (owner == nullptr) {
        return false;
    }
    const void *unowned = nullptr;
    return owner_.compare_exchange_strong(unowned, owner,
                                          std::memory_order_acquire,
                                          std::memory_order_relaxed);
}

bool Probe::init(const void *owner, bool force)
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

bool Probe::deinit(const void *owner)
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

bool Probe::release(const void *owner) noexcept
{
    if (owner == nullptr) {
        return false;
    }
    const void *expected = owner;
    return owner_.compare_exchange_strong(expected, nullptr,
                                          std::memory_order_release,
                                          std::memory_order_relaxed);
}

bool Probe::is_owned_by(const void *owner) const noexcept
{
    return (owner != nullptr) &&
           (owner_.load(std::memory_order_acquire) == owner);
}

bool Probe::is_owned() const noexcept
{
    return owner_.load(std::memory_order_acquire) != nullptr;
}

void Probe::set_swd_config(const SwdConfig &config)
{
    if (!is_owned()) {
        return;
    }
    swd_config_ = config;
    if (swd_config_.turnaround_cycles == 0) {
        swd_config_.turnaround_cycles = 1;
    }
}

void Probe::set_pins(uint8_t value, uint8_t select)
{
    if (!is_owned()) {
        return;
    }
    if ((select & (1u << DAP_SWJ_SWCLK_TCK)) != 0) {
        swclk_write((value & (1u << DAP_SWJ_SWCLK_TCK)) != 0);
    }
    if ((select & (1u << DAP_SWJ_SWDIO_TMS)) != 0) {
        swdio_set_output(true);
        swdio_write((value & (1u << DAP_SWJ_SWDIO_TMS)) != 0);
    }
    if ((select & (1u << DAP_SWJ_nRESET)) != 0) {
        write_nreset((value & (1u << DAP_SWJ_nRESET)) != 0);
    }
}

void Probe::swj_sequence(uint32_t count, const uint8_t *data)
{
    if (!is_owned()) {
        return;
    }
    swdio_set_output(true);
    for (uint32_t bit_index = 0; bit_index < count; ++bit_index) {
        const uint32_t bit = (data[bit_index / 8u] >> (bit_index % 8u)) & 1u;
        write_bit(*this, bit);
    }
}

void Probe::swd_sequence(uint32_t info, const uint8_t *swdo, uint8_t *swdi)
{
    if (!is_owned()) {
        return;
    }
    uint32_t remaining = info & SWD_SEQUENCE_CLK;
    if (remaining == 0) {
        remaining = 64;
    }

    if ((info & SWD_SEQUENCE_DIN) != 0) {
        swdio_set_output(false);
        while (remaining != 0) {
            uint32_t value = 0;
            uint32_t bits = 8;
            for (; bits != 0 && remaining != 0; --bits, --remaining) {
                value >>= 1;
                value |= read_bit(*this) << 7;
            }
            value >>= bits;
            *swdi++ = static_cast<uint8_t>(value);
        }
        swdio_set_output(true);
        swdio_write(true);
    } else {
        swdio_set_output(true);
        while (remaining != 0) {
            uint32_t value = *swdo++;
            uint32_t bits = 8;
            for (; bits != 0 && remaining != 0; --bits, --remaining) {
                write_bit(*this, value);
                value >>= 1;
            }
        }
    }
}

uint8_t Probe::swd_transfer(uint32_t request, uint32_t *data)
{
    if (!is_owned()) {
        return 0;
    }
    uint32_t parity = 0;
    write_bit(*this, 1);
    for (uint32_t bit_index = 0; bit_index < 4; ++bit_index) {
        const uint32_t bit = (request >> bit_index) & 1u;
        write_bit(*this, bit);
        parity += bit;
    }
    write_bit(*this, parity);
    write_bit(*this, 0);
    write_bit(*this, 1);

    swdio_set_output(false);
    for (uint32_t cycle = swd_config_.turnaround_cycles; cycle != 0; --cycle) {
        clock_cycle(*this);
    }

    uint32_t ack = read_bit(*this);
    ack |= read_bit(*this) << 1;
    ack |= read_bit(*this) << 2;

    if (ack == DAP_TRANSFER_OK) {
        if ((request & DAP_TRANSFER_RnW) != 0) {
            uint32_t value = 0;
            parity = 0;
            for (uint32_t bit_index = 0; bit_index < 32; ++bit_index) {
                const uint32_t bit = read_bit(*this);
                parity += bit;
                value >>= 1;
                value |= bit << 31;
            }
            const uint32_t parity_bit = read_bit(*this);
            if (((parity ^ parity_bit) & 1u) != 0) {
                ack = DAP_TRANSFER_ERROR;
            }
            if (data != nullptr) {
                *data = value;
            }
            for (uint32_t cycle = swd_config_.turnaround_cycles; cycle != 0; --cycle) {
                clock_cycle(*this);
            }
            swdio_set_output(true);
        } else {
            for (uint32_t cycle = swd_config_.turnaround_cycles; cycle != 0; --cycle) {
                clock_cycle(*this);
            }
            swdio_set_output(true);
            uint32_t value = (data != nullptr) ? *data : 0;
            parity = 0;
            for (uint32_t bit_index = 0; bit_index < 32; ++bit_index) {
                write_bit(*this, value);
                parity += value;
                value >>= 1;
            }
            write_bit(*this, parity);
        }
    } else if (ack == DAP_TRANSFER_WAIT || ack == DAP_TRANSFER_FAULT) {
        if (swd_config_.always_data_phase && ((request & DAP_TRANSFER_RnW) != 0)) {
            for (uint32_t cycle = 0; cycle < 33; ++cycle) {
                clock_cycle(*this);
            }
        }
        for (uint32_t cycle = swd_config_.turnaround_cycles; cycle != 0; --cycle) {
            clock_cycle(*this);
        }
        swdio_set_output(true);
        if (swd_config_.always_data_phase && ((request & DAP_TRANSFER_RnW) == 0)) {
            swdio_write(false);
            for (uint32_t cycle = 0; cycle < 33; ++cycle) {
                clock_cycle(*this);
            }
        }
    } else {
        for (uint32_t cycle = swd_config_.turnaround_cycles + 33u; cycle != 0; --cycle) {
            clock_cycle(*this);
        }
        swdio_set_output(true);
    }

    // Idle clocks are part of every transfer, regardless of the ACK response.
    if (swd_config_.idle_cycles != 0) {
        swdio_write(false);
        for (uint32_t cycle = swd_config_.idle_cycles; cycle != 0; --cycle) {
            clock_cycle(*this);
        }
    }
    swdio_write(true);
    return static_cast<uint8_t>(ack);
}

} // namespace rtslink