#pragma once

#include <cstdint>

#include "probe.h"
#include "dap_config.h"
#include "dap_protocol.h"

namespace rtslink {

struct DapInfo {
    const char *vendor = DAP_MANUFACTURER_NAME;
    const char *product = DAP_PRODUCT_NAME;
    const char *serial = "000000000000";
    const char *version = DAP_VERSION;
};

// CMSIS-DAP command engine. Platform independent: it only talks to a Probe.
class Dap {
public:
    explicit Dap(Probe &probe, const DapInfo &info = DapInfo());
    ~Dap();

    Dap(const Dap &) = delete;
    Dap &operator=(const Dap &) = delete;

    void setup();

    const DapInfo &info() const { return info_; }

    // Process one CMSIS-DAP command.
    // Returns (request length << 16) | response length.
    uint32_t process_command(const uint8_t *request, uint8_t *response);

    // Process a DAP_ExecuteCommands packet (several commands per transfer).
    uint32_t execute_command(const uint8_t *request, uint8_t *response);

    // Called from USB interrupt context when DAP_TransferAbort arrives.
    void request_abort() { abort_ = true; }

private:
    uint32_t info(uint8_t id, uint8_t *out);
    uint32_t host_status(const uint8_t *req, uint8_t *resp);
    uint32_t connect(const uint8_t *req, uint8_t *resp);
    uint32_t disconnect(uint8_t *resp);
    uint32_t write_abort(const uint8_t *req, uint8_t *resp);
    uint32_t delay(const uint8_t *req, uint8_t *resp);
    uint32_t reset_target(uint8_t *resp);
    uint32_t swj_pins(const uint8_t *req, uint8_t *resp);
    uint32_t swj_clock(const uint8_t *req, uint8_t *resp);
    uint32_t swj_sequence(const uint8_t *req, uint8_t *resp);
    uint32_t swd_configure(const uint8_t *req, uint8_t *resp);
    uint32_t swd_sequence(const uint8_t *req, uint8_t *resp);
    uint32_t transfer_configure(const uint8_t *req, uint8_t *resp);
    uint32_t transfer(const uint8_t *req, uint8_t *resp);
    uint32_t transfer_swd(const uint8_t *req, uint8_t *resp);
    uint32_t transfer_block(const uint8_t *req, uint8_t *resp);
    uint32_t transfer_block_swd(const uint8_t *req, uint8_t *resp);
    uint32_t dummy_transfer(const uint8_t *req, uint8_t *resp);

    uint8_t swd_transfer(uint32_t request, uint32_t *data);
    uint8_t swd_transfer_retry(uint32_t request, uint32_t *data);
    bool command_uses_probe(uint8_t command) const;
    uint32_t probe_busy_response(uint8_t command, const uint8_t *req, uint8_t *resp) const;

    Probe &probe_;
    const DapInfo info_;

    uint8_t debug_port_ = DAP_PORT_DISABLED;
    uint16_t retry_count_ = 100;
    uint16_t match_retry_ = 0;
    uint32_t match_mask_ = 0;
    uint32_t last_timestamp_ = 0;
    uint32_t clock_hz_ = 0;
    SwdConfig swd_config_;
    bool clock_configured_ = false;
    bool probe_owned_ = false;
    volatile bool abort_ = false;
};

} // namespace rtslink
