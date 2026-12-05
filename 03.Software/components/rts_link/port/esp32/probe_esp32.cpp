#include "probe_esp32.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_private/esp_clk.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

#include "dap_protocol.h"

namespace rtslink {
namespace {

constexpr const char *kTag = "probe";

// Measured on the ESP32-S3 bit-bang loop: each half period costs a fixed
// overhead (GPIO writes, loop setup) plus a number of delay-loop iterations.
// Calibrating against these instead of the raw cycle count matters because the
// loop body costs more than one cycle per iteration; using the naive division
// makes the real SWCLK about half of the requested frequency.
constexpr uint32_t kHalfPeriodOverheadCycles = 17;
constexpr uint32_t kLoopCyclesX10 = 26;

} // namespace

Esp32Probe::Esp32Probe(const Esp32ProbeConfig &config)
    : config_(config)
{
    swclk_mask_ = (config_.swclk_pin >= 0 && config_.swclk_pin < 32) ? (1u << config_.swclk_pin) : 0;
    swdio_mask_ = (config_.swdio_pin >= 0 && config_.swdio_pin < 32) ? (1u << config_.swdio_pin) : 0;
    nrst_mask_ = (config_.nrst_pin >= 0 && config_.nrst_pin < 32) ? (1u << config_.nrst_pin) : 0;
    set_clock(config_.default_clock_hz);
}

bool Esp32Probe::init()
{
    if (swclk_mask_ == 0 || swdio_mask_ == 0) {
        ESP_LOGE(kTag, "invalid SWCLK/SWDIO pin (%d/%d), only GPIO 0..31 are supported",
                 config_.swclk_pin, config_.swdio_pin);
        return false;
    }

    if (!initialized_) {
        gpio_config_t io = {};
        io.pin_bit_mask = static_cast<uint64_t>(swclk_mask_) |
                          static_cast<uint64_t>(swdio_mask_) |
                          static_cast<uint64_t>(nrst_mask_);
        io.mode = GPIO_MODE_INPUT_OUTPUT;
        io.pull_up_en = GPIO_PULLUP_ENABLE;
        io.pull_down_en = GPIO_PULLDOWN_DISABLE;
        io.intr_type = GPIO_INTR_DISABLE;
        if (gpio_config(&io) != ESP_OK) {
            ESP_LOGE(kTag, "gpio_config failed");
            return false;
        }
        initialized_ = true;
        set_clock(clock_hz_);
    }

    // Idle SWD state: both lines high, SWDIO driven, reset released.
    clk_high();
    dio_output_enable();
    dio_write(1);
    nrst_write(1);
    return true;
}

void Esp32Probe::deinit()
{
    if (!initialized_) {
        return;
    }
    // Release the bus: turn the pins into inputs (high-Z with pull-up).
    gpio_set_direction(static_cast<gpio_num_t>(config_.swclk_pin), GPIO_MODE_INPUT);
    gpio_set_direction(static_cast<gpio_num_t>(config_.swdio_pin), GPIO_MODE_INPUT);
    if (nrst_mask_ != 0) {
        gpio_set_direction(static_cast<gpio_num_t>(config_.nrst_pin), GPIO_MODE_INPUT);
    }
    initialized_ = false;
}

void Esp32Probe::set_clock(uint32_t hz)
{
    clock_hz_ = hz;

    const uint32_t half_period =
        (hz == 0) ? 0 : static_cast<uint32_t>(esp_clk_cpu_freq()) / (2u * hz);

    if (half_period <= kHalfPeriodOverheadCycles + (kLoopCyclesX10 / 10u)) {
        // Faster than the bit-bang loop can sustain: run flat out.
        fast_clock_ = true;
        delay_units_ = 1;
        return;
    }

    const uint32_t budget = half_period - kHalfPeriodOverheadCycles;
    uint32_t units = ((budget * 10u) + (kLoopCyclesX10 / 2u)) / kLoopCyclesX10;
    if (units == 0) {
        units = 1;
    }
    delay_units_ = units;
    fast_clock_ = false;
}

void Esp32Probe::set_swd_config(const SwdConfig &config)
{
    swd_config_ = config;
    if (swd_config_.turnaround_cycles == 0) {
        swd_config_.turnaround_cycles = 1;
    }
}

void Esp32Probe::bit_delay()
{
    if (fast_clock_) {
        __asm__ __volatile__("nop");
        return;
    }
    uint32_t n = delay_units_;
    while (--n != 0) {
        __asm__ __volatile__("nop");
    }
}

IRAM_ATTR void Esp32Probe::clock_cycle()
{
    clk_low();
    bit_delay();
    clk_high();
    bit_delay();
}

IRAM_ATTR void Esp32Probe::write_bit(uint32_t bit)
{
    dio_write(bit);
    clk_low();
    bit_delay();
    clk_high();
    bit_delay();
}

IRAM_ATTR void Esp32Probe::read_bit(uint32_t &bit)
{
    clk_low();
    bit_delay();
    bit = dio_read();
    clk_high();
    bit_delay();
}

IRAM_ATTR void Esp32Probe::swj_sequence(uint32_t count, const uint8_t *data)
{
    uint32_t value = 0;
    uint32_t bits = 0;

    dio_output_enable();
    while (count-- != 0) {
        if (bits == 0) {
            value = *data++;
            bits = 8;
        }
        dio_write(value & 1u);
        clock_cycle();
        value >>= 1;
        bits--;
    }
}

IRAM_ATTR void Esp32Probe::swd_sequence(uint32_t info, const uint8_t *swdo, uint8_t *swdi)
{
    uint32_t remaining = info & SWD_SEQUENCE_CLK;
    if (remaining == 0) {
        remaining = 64;
    }

    if ((info & SWD_SEQUENCE_DIN) != 0) {
        dio_output_disable();
        while (remaining != 0) {
            uint32_t value = 0;
            uint32_t bits = 8;
            for (; bits != 0 && remaining != 0; bits--, remaining--) {
                uint32_t bit;
                read_bit(bit);
                value >>= 1;
                value |= bit << 7;
            }
            value >>= bits;
            *swdi++ = static_cast<uint8_t>(value);
        }
        dio_output_enable();
        dio_write(1);
    } else {
        dio_output_enable();
        while (remaining != 0) {
            uint32_t value = *swdo++;
            uint32_t bits = 8;
            for (; bits != 0 && remaining != 0; bits--, remaining--) {
                write_bit(value & 1u);
                value >>= 1;
            }
        }
    }
}

IRAM_ATTR uint8_t Esp32Probe::swd_transfer(uint32_t request, uint32_t *data)
{
    uint32_t ack;
    uint32_t bit;
    uint32_t value;
    uint32_t parity;
    uint32_t n;

    // Packet request: start, APnDP, RnW, A2, A3, parity, stop, park.
    parity = 0;
    write_bit(1);
    bit = request >> 0;
    write_bit(bit);
    parity += bit;
    bit = request >> 1;
    write_bit(bit);
    parity += bit;
    bit = request >> 2;
    write_bit(bit);
    parity += bit;
    bit = request >> 3;
    write_bit(bit);
    parity += bit;
    write_bit(parity);
    write_bit(0);
    write_bit(1);

    // Turnaround.
    dio_output_disable();
    for (n = swd_config_.turnaround_cycles; n != 0; n--) {
        clock_cycle();
    }

    // Acknowledge.
    read_bit(bit);
    ack = bit;
    read_bit(bit);
    ack |= bit << 1;
    read_bit(bit);
    ack |= bit << 2;

    if (ack == DAP_TRANSFER_OK) {
        if ((request & DAP_TRANSFER_RnW) != 0) {
            value = 0;
            parity = 0;
            for (n = 32; n != 0; n--) {
                read_bit(bit);
                parity += bit;
                value >>= 1;
                value |= bit << 31;
            }
            read_bit(bit);
            if (((parity ^ bit) & 1u) != 0) {
                ack = DAP_TRANSFER_ERROR;
            }
            if (data != nullptr) {
                *data = value;
            }
            for (n = swd_config_.turnaround_cycles; n != 0; n--) {
                clock_cycle();
            }
            dio_output_enable();
        } else {
            for (n = swd_config_.turnaround_cycles; n != 0; n--) {
                clock_cycle();
            }
            dio_output_enable();
            value = (data != nullptr) ? *data : 0;
            parity = 0;
            for (n = 32; n != 0; n--) {
                write_bit(value & 1u);
                parity += value;
                value >>= 1;
            }
            write_bit(parity);
        }

        // Idle cycles.
        n = swd_config_.idle_cycles;
        if (n != 0) {
            dio_write(0);
            for (; n != 0; n--) {
                clock_cycle();
            }
        }
        dio_write(1);
        return static_cast<uint8_t>(ack);
    }

    if (ack == DAP_TRANSFER_WAIT || ack == DAP_TRANSFER_FAULT) {
        if (swd_config_.always_data_phase && ((request & DAP_TRANSFER_RnW) != 0)) {
            for (n = 33; n != 0; n--) {
                clock_cycle();
            }
        }
        for (n = swd_config_.turnaround_cycles; n != 0; n--) {
            clock_cycle();
        }
        dio_output_enable();
        if (swd_config_.always_data_phase && ((request & DAP_TRANSFER_RnW) == 0)) {
            dio_write(0);
            for (n = 33; n != 0; n--) {
                clock_cycle();
            }
        }
        dio_write(1);
        return static_cast<uint8_t>(ack);
    }

    // Protocol error: back off the possible data phase.
    for (n = swd_config_.turnaround_cycles + 33u; n != 0; n--) {
        clock_cycle();
    }
    dio_output_enable();
    dio_write(1);
    return static_cast<uint8_t>(ack);
}

void Esp32Probe::set_pins(uint8_t value, uint8_t select)
{
    if ((select & (1u << DAP_SWJ_SWCLK_TCK)) != 0) {
        if ((value & (1u << DAP_SWJ_SWCLK_TCK)) != 0) {
            clk_high();
        } else {
            clk_low();
        }
    }
    if ((select & (1u << DAP_SWJ_SWDIO_TMS)) != 0) {
        dio_output_enable();
        dio_write((value >> DAP_SWJ_SWDIO_TMS) & 1u);
    }
    if ((select & (1u << DAP_SWJ_nRESET)) != 0) {
        nrst_write((value >> DAP_SWJ_nRESET) & 1u);
    }
}

uint8_t Esp32Probe::read_pins()
{
    uint8_t value = 0;
    if ((GPIO.out & swclk_mask_) != 0) {
        value |= 1u << DAP_SWJ_SWCLK_TCK;
    }
    if (dio_read() != 0) {
        value |= 1u << DAP_SWJ_SWDIO_TMS;
    }
    if (nrst_mask_ != 0 && (GPIO.out & nrst_mask_) != 0) {
        value |= 1u << DAP_SWJ_nRESET;
    }
    return value;
}

void Esp32Probe::reset_target()
{
    if (nrst_mask_ == 0) {
        return;
    }
    nrst_write(0);
    esp_rom_delay_us(20000);
    nrst_write(1);
    esp_rom_delay_us(10000);
}

void Esp32Probe::delay_us(uint32_t us)
{
    esp_rom_delay_us(us);
}

uint32_t Esp32Probe::timestamp()
{
    return static_cast<uint32_t>(esp_timer_get_time());
}

uint32_t Esp32Probe::timestamp_clock() const
{
    return DAP_TIMESTAMP_CLOCK;
}

} // namespace rtslink
