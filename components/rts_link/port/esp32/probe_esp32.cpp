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
constexpr uint32_t kHalfPeriodOverheadCycles = 17;
constexpr uint32_t kLoopCyclesX10 = 26;
// Keeps a very low requested frequency from turning every half clock into a
// multi-second busy loop.
constexpr uint32_t kMaxDelayUnits = 100000;

__attribute__((always_inline)) inline void delay_cycles(uint32_t units)
{
    while (--units != 0) {
        __asm__ __volatile__("nop");
    }
}

} // namespace

Esp32Probe::Esp32Probe(const Esp32ProbeConfig &config)
    : config_(config)
{
    swclk_mask_ = (config_.swclk_pin >= 0 && config_.swclk_pin < 32) ? (1u << config_.swclk_pin) : 0;
    swdio_mask_ = (config_.swdio_pin >= 0 && config_.swdio_pin < 32) ? (1u << config_.swdio_pin) : 0;
    nrst_mask_ = (config_.nrst_pin >= 0 && config_.nrst_pin < 32) ? (1u << config_.nrst_pin) : 0;
    set_clock(config_.default_clock_hz);
}

bool Esp32Probe::init_impl()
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

    clk_high();
    dio_output_enable();
    dio_write(1);
    nrst_write(1);
    return true;
}

void Esp32Probe::deinit_impl()
{
    if (!initialized_) {
        return;
    }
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
    if (hz == 0) {
        delay_units_ = 1;
        return;
    }
    const uint64_t half_period =
        static_cast<uint64_t>(esp_clk_cpu_freq()) / (2ULL * static_cast<uint64_t>(hz));

    if (half_period <= kHalfPeriodOverheadCycles + (kLoopCyclesX10 / 10u)) {
        delay_units_ = 1;
        return;
    }

    const uint64_t budget = half_period - kHalfPeriodOverheadCycles;
    uint64_t units = ((budget * 10u) + (kLoopCyclesX10 / 2u)) / kLoopCyclesX10;
    if (units == 0) {
        units = 1;
    }
    if (units > kMaxDelayUnits) {
        units = kMaxDelayUnits;
    }
    delay_units_ = static_cast<uint32_t>(units);
}

void Esp32Probe::swclk_write(bool high)
{
    high ? clk_high() : clk_low();
}

void Esp32Probe::swdio_write(bool high)
{
    dio_write(high ? 1u : 0u);
}

void Esp32Probe::swdio_set_output(bool enabled)
{
    enabled ? dio_output_enable() : dio_output_disable();
}

bool Esp32Probe::swdio_read()
{
    return dio_read() != 0;
}

void Esp32Probe::delay_clock()
{
    delay_cycles(delay_units_);
}

void Esp32Probe::write_nreset(bool high)
{
    nrst_write(high ? 1u : 0u);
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

uint32_t Esp32Probe::time_tick_ms()
{
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

} // namespace rtslink
