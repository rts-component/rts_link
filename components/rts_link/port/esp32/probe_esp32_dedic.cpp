#include "probe_esp32_dedic.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_private/esp_clk.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

#include "dap_protocol.h"

namespace rtslink {
namespace {

constexpr const char *kTag = "probe_dedic";

// Only one probe instance exists, and the hot loops are file local functions,
// so the SWDIO pin number is kept here for the release path.
int g_swdio_pin = -1;

// Measured on the ESP32-S3 bit-bang loop: each half period costs a fixed
// overhead (GPIO writes, loop setup) plus a number of delay-loop iterations.
// Calibrating against these instead of the raw cycle count matters because the
// loop body costs more than one cycle per iteration; using the naive division
// makes the real SWCLK about half of the requested frequency.
constexpr uint32_t kHalfPeriodOverheadCycles = 17;
constexpr uint32_t kLoopCyclesX10 = 26;

} // namespace

Esp32ProbeDedic::Esp32ProbeDedic(const Esp32ProbeDedicConfig &config)
    : config_(config)
{
    swclk_mask_ = (config_.swclk_pin >= 0 && config_.swclk_pin < 32) ? (1u << config_.swclk_pin) : 0;
    swdio_mask_ = (config_.swdio_pin >= 0 && config_.swdio_pin < 32) ? (1u << config_.swdio_pin) : 0;
    swclk_in_mask_ = swclk_mask_;
    swdio_in_mask_ = swdio_mask_;
    swdio_pin_mask_ = swdio_mask_;
    nrst_mask_ = (config_.nrst_pin >= 0 && config_.nrst_pin < 32) ? (1u << config_.nrst_pin) : 0;
    set_clock(config_.default_clock_hz);
}

bool Esp32ProbeDedic::init_impl()
{
    if (config_.swclk_pin < 0 || config_.swclk_pin >= 32 ||
        config_.swdio_pin < 0 || config_.swdio_pin >= 32) {
        ESP_LOGE(kTag, "invalid SWCLK/SWDIO pin (%d/%d), only GPIO 0..31 are supported",
                 config_.swclk_pin, config_.swdio_pin);
        return false;
    }

    if (!initialized_) {
        const uint32_t swclk_pin_mask = 1u << config_.swclk_pin;
        const uint32_t swdio_pin_mask = 1u << config_.swdio_pin;
        swdio_pin_mask_ = swdio_pin_mask;
        g_swdio_pin = config_.swdio_pin;

        gpio_config_t io = {};
        io.pin_bit_mask = static_cast<uint64_t>(swclk_pin_mask) |
                          static_cast<uint64_t>(swdio_pin_mask) |
                          static_cast<uint64_t>(nrst_mask_);
        io.mode = GPIO_MODE_INPUT_OUTPUT;
        io.pull_up_en = GPIO_PULLUP_ENABLE;
        io.pull_down_en = GPIO_PULLDOWN_DISABLE;
        io.intr_type = GPIO_INTR_DISABLE;
        if (gpio_config(&io) != ESP_OK) {
            ESP_LOGE(kTag, "gpio_config failed");
            return false;
        }

        const int gpios[2] = {config_.swclk_pin, config_.swdio_pin};
        dedic_gpio_bundle_config_t bundle_config = {};
        bundle_config.gpio_array = gpios;
        bundle_config.array_size = 2;
        bundle_config.flags.out_en = 1;
        bundle_config.flags.in_en = 1;
        if (dedic_gpio_new_bundle(&bundle_config, &dedic_bundle_) != ESP_OK) {
            ESP_LOGE(kTag, "dedic_gpio_new_bundle failed");
            return false;
        }

        uint32_t out_offset = 0;
        uint32_t in_offset = 0;
        dedic_gpio_get_out_offset(dedic_bundle_, &out_offset);
        dedic_gpio_get_in_offset(dedic_bundle_, &in_offset);

        // Channel bits, in gpio_array order (SWCLK first, SWDIO second).
        swclk_mask_ = 1u << out_offset;
        swdio_mask_ = 1u << (out_offset + 1u);
        swclk_in_mask_ = 1u << in_offset;
        swdio_in_mask_ = 1u << (in_offset + 1u);

        // The matrix routes the dedicated channel with the peripheral output
        // enable selected; SWD could then never release SWDIO for the ACK.
        // Force the enable to follow GPIO_ENABLE instead.
        GPIO.func_out_sel_cfg[config_.swclk_pin].oen_sel = 0;
        GPIO.func_out_sel_cfg[config_.swdio_pin].oen_sel = 0;

        ESP_LOGI(kTag, "dedicated GPIO: out channels %u/%u, in channels %u/%u",
                 static_cast<unsigned>(out_offset), static_cast<unsigned>(out_offset + 1u),
                 static_cast<unsigned>(in_offset), static_cast<unsigned>(in_offset + 1u));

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

void Esp32ProbeDedic::deinit_impl()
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
    if (dedic_bundle_ != nullptr) {
        dedic_gpio_del_bundle(dedic_bundle_);
        dedic_bundle_ = nullptr;
    }
    initialized_ = false;
}

void Esp32ProbeDedic::dio_output_disable()
{
    gpio_output_disable(static_cast<gpio_num_t>(config_.swdio_pin));
}

void Esp32ProbeDedic::set_clock(uint32_t hz)
{
    clock_hz_ = hz;

    const uint32_t half_period =
        (hz == 0) ? 0 : static_cast<uint32_t>(esp_clk_cpu_freq()) / (2u * hz);

    if (half_period <= kHalfPeriodOverheadCycles + (kLoopCyclesX10 / 10u)) {
        // Faster than the bit-bang loop can sustain: run flat out.
        delay_units_ = 1;
        return;
    }

    const uint32_t budget = half_period - kHalfPeriodOverheadCycles;
    uint32_t units = ((budget * 10u) + (kLoopCyclesX10 / 2u)) / kLoopCyclesX10;
    if (units == 0) {
        units = 1;
    }
    delay_units_ = units;
}

void Esp32ProbeDedic::set_swd_config(const SwdConfig &config)
{
    swd_config_ = config;
    if (swd_config_.turnaround_cycles == 0) {
        swd_config_.turnaround_cycles = 1;
    }
}

namespace {

using dedic::wire_hi;
using dedic::wire_in;
using dedic::wire_lo;

// Re-driving the pad only sets the enable bit: gpio_output_enable() would route
// the pin back to plain GPIO and disconnect the dedicated channel.
inline void dir_hi(uint32_t)
{
    if (g_swdio_pin >= 0) {
        GPIO.enable_w1ts = 1u << g_swdio_pin;
    }
}

// Releasing the pad has to go through the driver: with the pin driven by the
// GPIO matrix its output enable comes from the peripheral, so clearing the
// GPIO_ENABLE bit alone leaves it driven.
inline void dir_lo(uint32_t)
{
    if (g_swdio_pin >= 0) {
        gpio_output_disable(static_cast<gpio_num_t>(g_swdio_pin));
    }
}

// units >= 1; --units == 0 means "no delay" for this half period (the host
// asked for more clock than the bit-bang loop can sustain)..
__attribute__((always_inline)) inline void delay_cycles(uint32_t units)
{
    while (--units != 0) {
        __asm__ __volatile__("nop");
    }
}

__attribute__((always_inline)) inline void clk_cycle(uint32_t clk, uint32_t units)
{
    wire_lo(clk);
    delay_cycles(units);
    wire_hi(clk);
    delay_cycles(units);
}

__attribute__((always_inline)) inline void write_bit(uint32_t clk, uint32_t dio, uint32_t bit,
                                                     uint32_t units)
{
    // A branch beats a second GPIO store: a store costs about as much as a
    // taken branch.
    if ((bit & 1u) != 0) {
        wire_hi(dio);
    } else {
        wire_lo(dio);
    }
    wire_lo(clk);
    delay_cycles(units);
    wire_hi(clk);
    delay_cycles(units);
}

__attribute__((always_inline)) inline uint32_t read_bit(uint32_t clk, uint32_t dio_in, uint32_t units)
{
    wire_lo(clk);
    delay_cycles(units);
    const uint32_t level = wire_in();
    wire_hi(clk);
    delay_cycles(units);
    return (level & dio_in) != 0 ? 1u : 0u;
}

IRAM_ATTR void swj_sequence_body(uint32_t clk, uint32_t dio, uint32_t units, uint32_t count,
                                 const uint8_t *data)
{
    uint32_t value = 0;
    uint32_t bits = 0;

    dir_hi(dio);
    while (count-- != 0) {
        if (bits == 0) {
            value = *data++;
            bits = 8;
        }
        write_bit(clk, dio, value, units);
        value >>= 1;
        bits--;
    }
}

IRAM_ATTR void swd_sequence_body(uint32_t clk, uint32_t dio, uint32_t dio_in, uint32_t units,
                                 uint32_t info, const uint8_t *swdo, uint8_t *swdi)
{
    uint32_t remaining = info & SWD_SEQUENCE_CLK;
    if (remaining == 0) {
        remaining = 64;
    }

    if ((info & SWD_SEQUENCE_DIN) != 0) {
        dir_lo(dio);
        while (remaining != 0) {
            uint32_t value = 0;
            uint32_t bits = 8;
            for (; bits != 0 && remaining != 0; bits--, remaining--) {
                value >>= 1;
                value |= read_bit(clk, dio_in, units) << 7;
            }
            value >>= bits;
            *swdi++ = static_cast<uint8_t>(value);
        }
        dir_hi(dio);
        wire_hi(dio);
    } else {
        dir_hi(dio);
        while (remaining != 0) {
            uint32_t value = *swdo++;
            uint32_t bits = 8;
            for (; bits != 0 && remaining != 0; bits--, remaining--) {
                write_bit(clk, dio, value, units);
                value >>= 1;
            }
        }
    }
}

IRAM_ATTR uint8_t swd_transfer_body(uint32_t clk, uint32_t dio, uint32_t dio_in, uint32_t units,
                                    uint32_t turnaround, uint32_t idle_cycles,
                                    bool always_data_phase, uint32_t request, uint32_t *data)
{
    uint32_t ack;
    uint32_t bit;
    uint32_t value;
    uint32_t parity;
    uint32_t n;

    // Packet request: start, APnDP, RnW, A2, A3, parity, stop, park.
    parity = 0;
    write_bit(clk, dio, 1, units);
    bit = request >> 0;
    write_bit(clk, dio, bit, units);
    parity += bit;
    bit = request >> 1;
    write_bit(clk, dio, bit, units);
    parity += bit;
    bit = request >> 2;
    write_bit(clk, dio, bit, units);
    parity += bit;
    bit = request >> 3;
    write_bit(clk, dio, bit, units);
    parity += bit;
    write_bit(clk, dio, parity, units);
    write_bit(clk, dio, 0, units);
    write_bit(clk, dio, 1, units);

    // Turnaround.
    dir_lo(dio);
    for (n = turnaround; n != 0; n--) {
        clk_cycle(clk, units);
    }

    // Acknowledge.
    bit = read_bit(clk, dio_in, units);
    ack = bit;
    bit = read_bit(clk, dio_in, units);
    ack |= bit << 1;
    bit = read_bit(clk, dio_in, units);
    ack |= bit << 2;

    if (ack == DAP_TRANSFER_OK) {
        if ((request & DAP_TRANSFER_RnW) != 0) {
            value = 0;
            parity = 0;
            for (n = 32; n != 0; n--) {
                bit = read_bit(clk, dio_in, units);
                parity += bit;
                value >>= 1;
                value |= bit << 31;
            }
            bit = read_bit(clk, dio_in, units);
            if (((parity ^ bit) & 1u) != 0) {
                ack = DAP_TRANSFER_ERROR;
            }
            if (data != nullptr) {
                *data = value;
            }
            for (n = turnaround; n != 0; n--) {
                clk_cycle(clk, units);
            }
            dir_hi(dio);
        } else {
            for (n = turnaround; n != 0; n--) {
                clk_cycle(clk, units);
            }
            dir_hi(dio);
            value = (data != nullptr) ? *data : 0;
            parity = 0;
            for (n = 32; n != 0; n--) {
                write_bit(clk, dio, value, units);
                parity += value;
                value >>= 1;
            }
            write_bit(clk, dio, parity, units);
        }

        // Idle cycles.
        n = idle_cycles;
        if (n != 0) {
            wire_lo(dio);
            for (; n != 0; n--) {
                clk_cycle(clk, units);
            }
        }
        wire_hi(dio);
        return static_cast<uint8_t>(ack);
    }

    if (ack == DAP_TRANSFER_WAIT || ack == DAP_TRANSFER_FAULT) {
        if (always_data_phase && ((request & DAP_TRANSFER_RnW) != 0)) {
            for (n = 33; n != 0; n--) {
                clk_cycle(clk, units);
            }
        }
        for (n = turnaround; n != 0; n--) {
            clk_cycle(clk, units);
        }
        dir_hi(dio);
        if (always_data_phase && ((request & DAP_TRANSFER_RnW) == 0)) {
            wire_lo(dio);
            for (n = 33; n != 0; n--) {
                clk_cycle(clk, units);
            }
        }
        wire_hi(dio);
        return static_cast<uint8_t>(ack);
    }

    // Protocol error: back off the possible data phase.
    for (n = turnaround + 33u; n != 0; n--) {
        clk_cycle(clk, units);
    }
    dir_hi(dio);
    wire_hi(dio);
    return static_cast<uint8_t>(ack);
}

} // namespace

IRAM_ATTR void Esp32ProbeDedic::swj_sequence(uint32_t count, const uint8_t *data)
{
    swj_sequence_body(swclk_mask_, swdio_mask_, delay_units_, count, data);
}

IRAM_ATTR void Esp32ProbeDedic::swd_sequence(uint32_t info, const uint8_t *swdo, uint8_t *swdi)
{
    swd_sequence_body(swclk_mask_, swdio_mask_, swdio_in_mask_, delay_units_, info, swdo, swdi);
}

IRAM_ATTR uint8_t Esp32ProbeDedic::swd_transfer(uint32_t request, uint32_t *data)
{
    return swd_transfer_body(swclk_mask_, swdio_mask_, swdio_in_mask_, delay_units_,
                             swd_config_.turnaround_cycles, swd_config_.idle_cycles,
                             swd_config_.always_data_phase, request, data);
}

void Esp32ProbeDedic::set_pins(uint8_t value, uint8_t select)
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

uint8_t Esp32ProbeDedic::read_pins()
{
    const uint32_t level = dedic::wire_in();
    uint8_t value = 0;
    if ((level & swclk_in_mask_) != 0) {
        value |= 1u << DAP_SWJ_SWCLK_TCK;
    }
    if ((level & swdio_in_mask_) != 0) {
        value |= 1u << DAP_SWJ_SWDIO_TMS;
    }
    if (nrst_mask_ != 0 && (GPIO.out & nrst_mask_) != 0) {
        value |= 1u << DAP_SWJ_nRESET;
    }
    return value;
}

void Esp32ProbeDedic::reset_target()
{
    if (nrst_mask_ == 0) {
        return;
    }
    nrst_write(0);
    esp_rom_delay_us(20000);
    nrst_write(1);
    esp_rom_delay_us(10000);
}

void Esp32ProbeDedic::delay_us(uint32_t us)
{
    esp_rom_delay_us(us);
}

uint32_t Esp32ProbeDedic::timestamp()
{
    return static_cast<uint32_t>(esp_timer_get_time());
}

uint32_t Esp32ProbeDedic::timestamp_clock() const
{
    return DAP_TIMESTAMP_CLOCK;
}

} // namespace rtslink
