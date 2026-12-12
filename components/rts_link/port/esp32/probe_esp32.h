#pragma once

#include <cstdint>

#include "esp_attr.h"
#include "soc/gpio_struct.h"

#include "probe.h"
#include "dap_config.h"

namespace rtslink {

struct Esp32ProbeConfig {
    int swclk_pin = DAP_SWCLK_PIN;
    int swdio_pin = DAP_SWDIO_PIN;
    int nrst_pin = DAP_NRST_PIN;
    uint32_t default_clock_hz = DAP_DEFAULT_CLOCK_HZ;
};

// Bit-banged SWD probe using the ESP32-S3 GPIO peripheral.
class Esp32Probe final : public Probe {
public:
    explicit Esp32Probe(const Esp32ProbeConfig &config = Esp32ProbeConfig());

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

    // GPIO helpers for the cold paths (init / set_pins / read_pins). The hot
    // bit-bang loops have their own copies inside probe_esp32.cpp.
    __attribute__((always_inline)) inline static void gpio_out_hi(uint32_t mask) { GPIO.out_w1ts = mask; }
    __attribute__((always_inline)) inline static void gpio_out_lo(uint32_t mask) { GPIO.out_w1tc = mask; }
    __attribute__((always_inline)) inline static void gpio_dir_hi(uint32_t mask) { GPIO.enable_w1ts = mask; }
    __attribute__((always_inline)) inline static void gpio_dir_lo(uint32_t mask) { GPIO.enable_w1tc = mask; }
    __attribute__((always_inline)) inline static uint32_t gpio_in() { return GPIO.in; }

    inline void clk_low() { gpio_out_lo(swclk_mask_); }
    inline void clk_high() { gpio_out_hi(swclk_mask_); }
    inline void dio_write(uint32_t bit)
    {
        if (bit & 1u) {
            gpio_out_hi(swdio_mask_);
        } else {
            gpio_out_lo(swdio_mask_);
        }
    }
    inline uint32_t dio_read() const { return (gpio_in() & swdio_mask_) ? 1u : 0u; }
    inline void dio_output_enable() { gpio_dir_hi(swdio_mask_); }
    inline void dio_output_disable() { gpio_dir_lo(swdio_mask_); }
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

    Esp32ProbeConfig config_;
    uint32_t swclk_mask_ = 0;
    uint32_t swdio_mask_ = 0;
    uint32_t nrst_mask_ = 0;

    SwdConfig swd_config_;
    uint32_t delay_units_ = 1;
    uint32_t clock_hz_ = 0;
    bool initialized_ = false;
};

} // namespace rtslink
