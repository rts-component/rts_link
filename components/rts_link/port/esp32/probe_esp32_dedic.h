#pragma once

#include <cstdint>

#include "esp_attr.h"
#include "driver/dedic_gpio.h"
#include "driver/gpio.h"
#include "soc/gpio_struct.h"

#include "probe.h"
#include "dap_config.h"

namespace rtslink {
namespace dedic {

// Dedicated GPIO: CPU-local channels routed to the pins through the GPIO
// matrix. Writing a channel is a single instruction - no APB access, no memory
// barrier - so this file never touches GPIO.out_w1ts.
//
// The masks passed around are *channel* bits (1 << channel), not pin masks.
__attribute__((always_inline)) inline void wire_hi(uint32_t channel_mask)
{
    __asm__ __volatile__("ee.wr_mask_gpio_out %0, %1" ::"r"(channel_mask), "r"(channel_mask));
}

__attribute__((always_inline)) inline void wire_lo(uint32_t channel_mask)
{
    // Operand order is (value, mask): a zero value clears the selected bits.
    __asm__ __volatile__("ee.wr_mask_gpio_out %0, %1" ::"r"(0u), "r"(channel_mask));
}

__attribute__((always_inline)) inline uint32_t wire_in()
{
    uint32_t value;
    __asm__ __volatile__("ee.get_gpio_in %0" : "=r"(value));
    return value;
}

} // namespace dedic

struct Esp32ProbeDedicConfig {
    int swclk_pin = DAP_SWCLK_PIN;
    int swdio_pin = DAP_SWDIO_PIN;
    int nrst_pin = DAP_NRST_PIN;
    uint32_t default_clock_hz = DAP_DEFAULT_CLOCK_HZ;
};

// SWD bit-banged over the ESP32-S3 dedicated GPIO channels.
//
// Kept intentionally separate from probe_esp32.* (which drives the pins through
// GPIO.out_w1ts) so that fixing or tuning one implementation can never disturb
// the other. The SWD protocol code is duplicated on purpose.
class Esp32ProbeDedic final : public Probe {
public:
    explicit Esp32ProbeDedic(const Esp32ProbeDedicConfig &config = Esp32ProbeDedicConfig());

    void set_clock(uint32_t hz) override;
    void set_swd_config(const SwdConfig &config) override;
    void swj_sequence(uint32_t count, const uint8_t *data) override;
    void swd_sequence(uint32_t info, const uint8_t *swdo, uint8_t *swdi) override;
    uint8_t swd_transfer(uint32_t request, uint32_t *data) override;
    void set_pins(uint8_t value, uint8_t select) override;
    uint8_t read_pins() override;
    void reset_target() override;
    void delay_us(uint32_t us) override;
    uint32_t timestamp() override;
    uint32_t timestamp_clock() const override;

private:
    bool init_impl() override;
    void deinit_impl() override;

    // Cold paths. They go through the same wire primitives as the hot loop.
    inline void clk_low() { dedic::wire_lo(swclk_mask_); }
    inline void clk_high() { dedic::wire_hi(swclk_mask_); }
    inline void dio_write(uint32_t bit)
    {
        if (bit & 1u) {
            dedic::wire_hi(swdio_mask_);
        } else {
            dedic::wire_lo(swdio_mask_);
        }
    }
    inline uint32_t dio_read() const { return (dedic::wire_in() & swdio_in_mask_) ? 1u : 0u; }

    // Releasing SWDIO needs the driver call: with the pad driven by the GPIO
    // matrix its output enable comes from the peripheral, so clearing the
    // GPIO_ENABLE bit alone does not make the pin high-Z. gpio_output_disable()
    // also resets oen_sel, after which GPIO_ENABLE is authoritative again -
    // that is why re-driving only sets the enable bit and never calls
    // gpio_output_enable() (which would route the pin back to plain GPIO).
    inline void dio_output_enable() { GPIO.enable_w1ts = swdio_pin_mask_; }
    inline void dio_output_disable();

    inline void nrst_write(uint32_t level)
    {
        if (nrst_mask_ == 0) {
            return;
        }
        if (level & 1u) {
            GPIO.out_w1ts = nrst_mask_;
        } else {
            GPIO.out_w1tc = nrst_mask_;
        }
    }

    Esp32ProbeDedicConfig config_;
    uint32_t swclk_mask_ = 0;    // output channel bit of SWCLK
    uint32_t swdio_mask_ = 0;    // output channel bit of SWDIO
    uint32_t swclk_in_mask_ = 0; // input channel bit of SWCLK
    uint32_t swdio_in_mask_ = 0; // input channel bit of SWDIO
    uint32_t swdio_pin_mask_ = 0;
    uint32_t nrst_mask_ = 0;
    dedic_gpio_bundle_handle_t dedic_bundle_ = nullptr;

    SwdConfig swd_config_;
    uint32_t delay_units_ = 1;
    uint32_t clock_hz_ = 0;
    bool initialized_ = false;
};

} // namespace rtslink
