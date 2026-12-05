#pragma once

#include <cstdint>

#include "esp_attr.h"
#include "soc/gpio_struct.h"

#include "probe.h"
#include "rts_dap_config.h"

namespace rts {

struct Esp32ProbeConfig {
    int swclk_pin = RTS_DAP_SWCLK_PIN;
    int swdio_pin = RTS_DAP_SWDIO_PIN;
    int nrst_pin = RTS_DAP_NRST_PIN;
    uint32_t default_clock_hz = RTS_DAP_DEFAULT_CLOCK_HZ;
};

// Bit-banged SWD probe using the ESP32-S3 GPIO peripheral.
class Esp32Probe final : public Probe {
public:
    explicit Esp32Probe(const Esp32ProbeConfig &config = Esp32ProbeConfig());

    bool init() override;
    void deinit() override;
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
    void clock_cycle();
    void write_bit(uint32_t bit);
    void read_bit(uint32_t &bit);
    void bit_delay();

    inline void clk_low() { GPIO.out_w1tc = swclk_mask_; }
    inline void clk_high() { GPIO.out_w1ts = swclk_mask_; }
    inline void dio_write(uint32_t bit)
    {
        if (bit & 1u) {
            GPIO.out_w1ts = swdio_mask_;
        } else {
            GPIO.out_w1tc = swdio_mask_;
        }
    }
    inline uint32_t dio_read() const { return (GPIO.in & swdio_mask_) ? 1u : 0u; }
    inline void dio_output_enable() { GPIO.enable_w1ts = swdio_mask_; }
    inline void dio_output_disable() { GPIO.enable_w1tc = swdio_mask_; }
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
    bool fast_clock_ = true;
    bool initialized_ = false;
};

} // namespace rts
