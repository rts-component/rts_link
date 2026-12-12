#include "dap.h"

#include <cstring>

#include "dap_config.h"
#include "dap_protocol.h"

namespace rtslink {
namespace {

inline uint32_t le32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline void put32(uint8_t *p, uint32_t v)
{
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

inline uint8_t string_info(const char *str, uint8_t *out)
{
    if (str == nullptr || str[0] == '\0') {
        return 0;
    }
    // CMSIS-DAP includes the terminating null in the reported length.
    size_t length = std::strlen(str) + 1;
    if (length > 255) {
        length = 255;
    }
    std::memcpy(out, str, length);
    return static_cast<uint8_t>(length);
}

// True when the first `count` bits of `data` (LSB first) are all set.
inline bool all_bits_set(uint32_t count, const uint8_t *data)
{
    while (count >= 8) {
        if (*data++ != 0xFF) {
            return false;
        }
        count -= 8;
    }
    if (count != 0) {
        const uint8_t mask = static_cast<uint8_t>((1u << count) - 1u);
        if ((*data & mask) != mask) {
            return false;
        }
    }
    return true;
}

// Line reset is >= 50 SWCLK cycles with SWDIO high.
constexpr uint32_t kLineResetMinBits = 50;
constexpr uint32_t kIdleCyclesAfterReset = 2;

} // namespace

Dap::Dap(Probe &probe, const DapInfo &info)
    : probe_(probe), info_(info)
{
    setup();
}

Dap::~Dap()
{
    if (probe_owned_) {
        probe_.deinit(this);
        probe_.release(this);
    }
}

void Dap::setup()
{
    if (probe_owned_) {
        probe_.deinit(this);
        probe_.release(this);
        probe_owned_ = false;
    }
    debug_port_ = DAP_PORT_DISABLED;
    retry_count_ = 100;
    match_retry_ = 0;
    match_mask_ = 0;
    last_timestamp_ = 0;
    clock_hz_ = 0;
    clock_configured_ = false;
    swd_config_ = SwdConfig{};
    abort_ = false;
}

bool Dap::command_uses_probe(uint8_t command) const
{
    switch (command) {
    case ID_DAP_WriteABORT:
    case ID_DAP_Delay:
    case ID_DAP_ResetTarget:
    case ID_DAP_SWJ_Pins:
    case ID_DAP_SWJ_Clock:
    case ID_DAP_SWJ_Sequence:
    case ID_DAP_SWD_Configure:
    case ID_DAP_SWD_Sequence:
    case ID_DAP_TransferConfigure:
        return true;
    case ID_DAP_Transfer:
    case ID_DAP_TransferBlock:
        return debug_port_ == DAP_PORT_SWD;
    default:
        return false;
    }
}

uint32_t Dap::probe_busy_response(uint8_t command, const uint8_t *req,
                                  uint8_t *resp) const
{
    uint32_t request_length = 0;
    uint32_t response_length = 1;
    resp[0] = DAP_ERROR;

    switch (command) {
    case ID_DAP_WriteABORT:
        request_length = 4;
        break;
    case ID_DAP_Delay:
        request_length = 2;
        break;
    case ID_DAP_ResetTarget:
        response_length = 2;
        resp[1] = 0;
        break;
    case ID_DAP_SWJ_Pins:
        request_length = 6;
        // SWJ_Pins has no status byte to report that the Probe is busy.
        resp[0] = 0;
        break;
    case ID_DAP_SWJ_Clock:
        request_length = 4;
        break;
    case ID_DAP_SWJ_Sequence: {
        uint32_t count = req[0];
        if (count == 0) {
            count = 256;
        }
        request_length = 1u + ((count + 7u) >> 3);
        break;
    }
    case ID_DAP_SWD_Configure:
        request_length = 1;
        break;
    case ID_DAP_SWD_Sequence: {
        const uint32_t sequence_count = req[0];
        const uint8_t *sequence = req + 1;
        request_length = 1;
        for (uint32_t i = 0; i < sequence_count; ++i) {
            const uint32_t info = *sequence++;
            uint32_t bits = info & SWD_SEQUENCE_CLK;
            if (bits == 0) {
                bits = 64;
            }
            const uint32_t bytes = (bits + 7u) >> 3;
            ++request_length;
            if ((info & SWD_SEQUENCE_DIN) != 0) {
                response_length += bytes;
            } else {
                sequence += bytes;
                request_length += bytes;
            }
        }
        break;
    }
    case ID_DAP_TransferConfigure:
        request_length = 5;
        break;
    case ID_DAP_Transfer: {
        const uint32_t count = req[1];
        const uint8_t *transfer = req + 2;
        request_length = 2;
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t value = *transfer++;
            ++request_length;
            if ((value & DAP_TRANSFER_RnW) != 0) {
                if ((value & DAP_TRANSFER_MATCH_VALUE) != 0) {
                    transfer += 4;
                    request_length += 4;
                }
            } else {
                transfer += 4;
                request_length += 4;
            }
        }
        response_length = 2;
        resp[0] = 0;
        resp[1] = DAP_TRANSFER_ERROR;
        break;
    }
    case ID_DAP_TransferBlock: {
        const uint32_t count = static_cast<uint32_t>(req[1]) |
                               (static_cast<uint32_t>(req[2]) << 8);
        const uint8_t transfer = req[3];
        request_length = 4;
        if ((transfer & DAP_TRANSFER_RnW) == 0) {
            request_length += count * 4u;
        }
        response_length = 3;
        resp[0] = 0;
        resp[1] = 0;
        resp[2] = DAP_TRANSFER_ERROR;
        break;
    }
    default:
        break;
    }
    if ((command == ID_DAP_SWD_Sequence) && (response_length > 1)) {
        std::memset(resp + 1, 0, response_length - 1);
    }
    return (request_length << 16) | response_length;
}

uint32_t Dap::info(uint8_t id, uint8_t *out)
{
    switch (id) {
    case DAP_ID_VENDOR:
        return string_info(info_.vendor, out);
    case DAP_ID_PRODUCT:
        return string_info(info_.product, out);
    case DAP_ID_SER_NUM:
        return string_info(info_.serial, out);
    case DAP_ID_CMSIS_DAP_VER:
        return string_info(info_.version, out);
    case DAP_ID_PRODUCT_FW_VER:
        return string_info(info_.version, out);
    case DAP_ID_CAPABILITIES:
        // SWD, Atomic Commands (Queue/Execute), Timestamp.
        out[0] = (1u << 0) | (1u << 4) | (1u << 5);
        return 1;
    case DAP_ID_TIMESTAMP_CLOCK: {
        const uint32_t clock = probe_.timestamp_clock();
        put32(out, clock);
        return 4;
    }
    case DAP_ID_PACKET_COUNT:
        out[0] = DAP_PACKET_COUNT;
        return 1;
    case DAP_ID_PACKET_SIZE:
        out[0] = static_cast<uint8_t>(DAP_PACKET_SIZE);
        out[1] = static_cast<uint8_t>(DAP_PACKET_SIZE >> 8);
        return 2;
    default:
        return 0;
    }
}

uint32_t Dap::host_status(const uint8_t *req, uint8_t *resp)
{
    switch (req[0]) {
    case DAP_DEBUGGER_CONNECTED:
    case DAP_TARGET_RUNNING:
        resp[0] = DAP_OK;
        break;
    default:
        resp[0] = DAP_ERROR;
        break;
    }
    return 1;
}

uint32_t Dap::connect(const uint8_t *req, uint8_t *resp)
{
    uint8_t port = req[0];

    if (port == DAP_PORT_AUTODETECT) {
        port = DAP_PORT_SWD;
    }

    if (port != DAP_PORT_SWD) {
        if (probe_owned_) {
            probe_.deinit(this);
            probe_.release(this);
            probe_owned_ = false;
        }
        port = DAP_PORT_DISABLED;
        debug_port_ = DAP_PORT_DISABLED;
    } else if (probe_owned_) {
        debug_port_ = DAP_PORT_SWD;
    } else if (!probe_.try_acquire(this)) {
        port = DAP_PORT_DISABLED;
        debug_port_ = DAP_PORT_DISABLED;
    } else {
        probe_owned_ = true;
        if (!probe_.init(this, true)) {
            probe_.deinit(this);
            probe_.release(this);
            probe_owned_ = false;
            port = DAP_PORT_DISABLED;
            debug_port_ = DAP_PORT_DISABLED;
        } else {
            probe_.set_swd_config(swd_config_);
            if (clock_configured_) {
                probe_.set_clock(clock_hz_);
            }
            debug_port_ = DAP_PORT_SWD;
        }
    }

    resp[0] = port;
    return 1;
}

uint32_t Dap::disconnect(uint8_t *resp)
{
    debug_port_ = DAP_PORT_DISABLED;
    if (probe_owned_) {
        probe_.deinit(this);
        probe_.release(this);
        probe_owned_ = false;
    }
    resp[0] = DAP_OK;
    return 1;
}

uint32_t Dap::write_abort(const uint8_t *req, uint8_t *resp)
{
    uint32_t data = le32(req + 1);
    probe_.swd_transfer(DP_ABORT, &data);
    resp[0] = DAP_OK;
    return 1;
}

uint32_t Dap::delay(const uint8_t *req, uint8_t *resp)
{
    uint32_t us = static_cast<uint32_t>(req[0]) | (static_cast<uint32_t>(req[1]) << 8);
    probe_.delay_us(us);
    resp[0] = DAP_OK;
    return 1;
}

uint32_t Dap::reset_target(uint8_t *resp)
{
    probe_.reset_target();
    resp[0] = DAP_OK;
    resp[1] = 0; // Leave the target running.
    return 2;
}

uint32_t Dap::swj_pins(const uint8_t *req, uint8_t *resp)
{
    const uint8_t value = req[0];
    const uint8_t select = req[1];
    uint32_t wait_us = le32(req + 2);

    probe_.set_pins(value, select);

    if (wait_us != 0) {
        if (wait_us > 3000000u) {
            wait_us = 3000000u;
        }
        const uint32_t clock = probe_.timestamp_clock();
        uint32_t wait_ticks = static_cast<uint32_t>(
            (static_cast<uint64_t>(wait_us) * clock) / 1000000u);
        if (wait_ticks == 0) {
            wait_ticks = 1;
        }
        const uint32_t start = probe_.timestamp();
        while (((probe_.read_pins() ^ value) & select) != 0) {
            if (static_cast<uint32_t>(probe_.timestamp() - start) >= wait_ticks) {
                break;
            }
        }
    }

    resp[0] = probe_.read_pins();
    return 1;
}

uint32_t Dap::swj_clock(const uint8_t *req, uint8_t *resp)
{
    const uint32_t hz = le32(req);
    if (hz == 0) {
        resp[0] = DAP_ERROR;
        return 1;
    }
    clock_hz_ = hz;
    clock_configured_ = true;
    probe_.set_clock(hz);
    resp[0] = DAP_OK;
    return 1;
}

uint32_t Dap::swj_sequence(const uint8_t *req, uint8_t *resp)
{
    uint32_t count = req[0];
    if (count == 0) {
        count = 256;
    }
    const uint8_t *data = req + 1;
    probe_.swj_sequence(count, data);

    // Some targets (e.g. PY32F0) only answer after at least two idle clocks
    // with SWDIO low following a line reset. Not every host sends them, so the
    // probe adds them here; extra idle cycles are harmless for other targets.
    if (count >= kLineResetMinBits && all_bits_set(count, data)) {
        const uint8_t idle = 0x00;
        probe_.swj_sequence(kIdleCyclesAfterReset, &idle);
    }

    resp[0] = DAP_OK;
    const uint32_t request_length = ((count + 7u) >> 3) + 1u;
    return (request_length << 16) | 1u;
}

uint32_t Dap::swd_configure(const uint8_t *req, uint8_t *resp)
{
    const uint8_t value = req[0];
    swd_config_.turnaround_cycles = static_cast<uint8_t>((value & 0x03u) + 1u);
    swd_config_.always_data_phase = (value & 0x04u) != 0;
    probe_.set_swd_config(swd_config_);
    resp[0] = DAP_OK;
    return 1;
}

uint32_t Dap::swd_sequence(const uint8_t *req, uint8_t *resp)
{
    resp[0] = DAP_OK;

    uint8_t *out = resp + 1;
    uint32_t request_count = 1;
    uint32_t response_count = 1;
    uint32_t sequence_count = *req++;

    while (sequence_count-- != 0) {
        const uint32_t sequence_info = *req++;
        uint32_t bits = sequence_info & SWD_SEQUENCE_CLK;
        if (bits == 0) {
            bits = 64;
        }
        const uint32_t bytes = (bits + 7u) / 8u;

        probe_.swd_sequence(sequence_info, req, out);

        if (sequence_info & SWD_SEQUENCE_DIN) {
            request_count += 1;
            out += bytes;
            response_count += bytes;
        } else {
            if (bits >= kLineResetMinBits && all_bits_set(bits, req)) {
                const uint8_t idle = 0x00;
                probe_.swj_sequence(kIdleCyclesAfterReset, &idle);
            }
            req += bytes;
            request_count += bytes + 1;
        }
    }

    return (request_count << 16) | response_count;
}

uint32_t Dap::transfer_configure(const uint8_t *req, uint8_t *resp)
{
    swd_config_.idle_cycles = req[0];
    retry_count_ = static_cast<uint16_t>(req[1]) | (static_cast<uint16_t>(req[2]) << 8);
    match_retry_ = static_cast<uint16_t>(req[3]) | (static_cast<uint16_t>(req[4]) << 8);
    probe_.set_swd_config(swd_config_);
    resp[0] = DAP_OK;
    return 1;
}

uint8_t Dap::swd_transfer(uint32_t request, uint32_t *data)
{
    const uint8_t ack = probe_.swd_transfer(request, data);
    if ((ack == DAP_TRANSFER_OK) && (request & DAP_TRANSFER_TIMESTAMP)) {
        last_timestamp_ = probe_.timestamp();
    }
    return ack;
}

uint8_t Dap::swd_transfer_retry(uint32_t request, uint32_t *data)
{
    // A target that stalls its AHB bus (for example while the flash controller
    // erases a sector) answers WAIT for the whole operation, which can take far
    // longer than any sane retry count. Keep retrying until both the configured
    // retry count and a wall-clock budget are exhausted, otherwise debuggers
    // treat the transfer as a hard failure mid erase/program.
    constexpr uint32_t kWaitBudgetUs = 1000000;

    uint8_t ack = swd_transfer(request, data);
    if (ack != DAP_TRANSFER_WAIT) {
        return ack;
    }

    // Probe timestamps are free running and wrap, so measure the elapsed time
    // with unsigned arithmetic.
    const uint32_t budget = static_cast<uint32_t>(
        (static_cast<uint64_t>(kWaitBudgetUs) * probe_.timestamp_clock()) / 1000000u);
    const uint32_t start = probe_.timestamp();
    uint32_t retries = retry_count_;

    for (;;) {
        ack = swd_transfer(request, data);
        if (ack != DAP_TRANSFER_WAIT || abort_) {
            break;
        }
        if (retries != 0) {
            retries--;
        } else if (static_cast<uint32_t>(probe_.timestamp() - start) >= budget) {
            break;
        }
    }

    return ack;
}

uint32_t Dap::transfer_swd(const uint8_t *req, uint8_t *resp)
{
    const uint8_t *request_head = req;
    uint8_t *response_head = resp;

    uint32_t response_count = 0;
    uint8_t response_value = 0;
    resp += 2;

    abort_ = false;

    req++; // DAP index (only one device is supported)
    uint32_t request_count = *req++;

    uint32_t post_read = 0;
    uint32_t check_write = 0;
    uint32_t data = 0;

    for (; request_count != 0; request_count--) {
        const uint32_t request_value = *req++;

        if ((request_value & DAP_TRANSFER_RnW) != 0) {
            if (post_read) {
                if ((request_value & (DAP_TRANSFER_APnDP | DAP_TRANSFER_MATCH_VALUE)) ==
                    DAP_TRANSFER_APnDP) {
                    // Previous AP data, then post the next AP read.
                    response_value = swd_transfer_retry(request_value, &data);
                } else {
                    response_value = swd_transfer_retry(DP_RDBUFF | DAP_TRANSFER_RnW, &data);
                    post_read = 0;
                }
                if (response_value != DAP_TRANSFER_OK) {
                    break;
                }
                put32(resp, data);
                resp += 4;
                if (post_read && (request_value & DAP_TRANSFER_TIMESTAMP)) {
                    put32(resp, last_timestamp_);
                    resp += 4;
                }
            }

            if ((request_value & DAP_TRANSFER_MATCH_VALUE) != 0) {
                const uint32_t match_value = le32(req);
                req += 4;
                uint32_t match_retry = match_retry_;

                if ((request_value & DAP_TRANSFER_APnDP) != 0) {
                    response_value = swd_transfer_retry(request_value, nullptr);
                    if (response_value != DAP_TRANSFER_OK) {
                        break;
                    }
                }
                do {
                    response_value = swd_transfer_retry(request_value, &data);
                    if (response_value != DAP_TRANSFER_OK) {
                        break;
                    }
                } while (((data & match_mask_) != match_value) && match_retry-- && !abort_);

                if ((data & match_mask_) != match_value) {
                    response_value |= DAP_TRANSFER_MISMATCH;
                }
                if (response_value != DAP_TRANSFER_OK) {
                    break;
                }
            } else if ((request_value & DAP_TRANSFER_APnDP) != 0) {
                // AP read is posted, the value arrives with the next transfer.
                if (post_read == 0) {
                    response_value = swd_transfer_retry(request_value, nullptr);
                    if (response_value != DAP_TRANSFER_OK) {
                        break;
                    }
                    if ((request_value & DAP_TRANSFER_TIMESTAMP) != 0) {
                        put32(resp, last_timestamp_);
                        resp += 4;
                    }
                    post_read = 1;
                }
            } else {
                response_value = swd_transfer_retry(request_value, &data);
                if (response_value != DAP_TRANSFER_OK) {
                    break;
                }
                if ((request_value & DAP_TRANSFER_TIMESTAMP) != 0) {
                    put32(resp, last_timestamp_);
                    resp += 4;
                }
                put32(resp, data);
                resp += 4;
            }
            check_write = 0;
        } else {
            if (post_read) {
                response_value = swd_transfer_retry(DP_RDBUFF | DAP_TRANSFER_RnW, &data);
                if (response_value != DAP_TRANSFER_OK) {
                    break;
                }
                put32(resp, data);
                resp += 4;
                post_read = 0;
            }

            data = le32(req);
            req += 4;

            if ((request_value & DAP_TRANSFER_MATCH_MASK) != 0) {
                match_mask_ = data;
                response_value = DAP_TRANSFER_OK;
            } else {
                response_value = swd_transfer_retry(request_value, &data);
                if (response_value != DAP_TRANSFER_OK) {
                    break;
                }
                if ((request_value & DAP_TRANSFER_TIMESTAMP) != 0) {
                    put32(resp, last_timestamp_);
                    resp += 4;
                }
                check_write = 1;
            }
        }

        response_count++;
        if (abort_) {
            break;
        }
    }

    for (; request_count != 0; request_count--) {
        // Skip the transfers that were cancelled by an abort.
        const uint32_t request_value = *req++;
        if ((request_value & DAP_TRANSFER_RnW) != 0) {
            if ((request_value & DAP_TRANSFER_MATCH_VALUE) != 0) {
                req += 4;
            }
        } else {
            req += 4;
        }
    }

    if (response_value == DAP_TRANSFER_OK) {
        if (post_read) {
            response_value = swd_transfer_retry(DP_RDBUFF | DAP_TRANSFER_RnW, &data);
            if (response_value != DAP_TRANSFER_OK) {
                goto done;
            }
            put32(resp, data);
            resp += 4;
        } else if (check_write) {
            // Make sure the last write completed before reporting success.
            response_value = swd_transfer_retry(DP_RDBUFF | DAP_TRANSFER_RnW, nullptr);
        }
    }

done:
    response_head[0] = static_cast<uint8_t>(response_count);
    response_head[1] = response_value;

    return (static_cast<uint32_t>(req - request_head) << 16) |
           static_cast<uint32_t>(resp - response_head);
}

uint32_t Dap::transfer_block_swd(const uint8_t *req, uint8_t *resp)
{
    uint8_t *response_head = resp;
    uint32_t response_count = 0;
    uint8_t response_value = 0;
    resp += 3;

    abort_ = false;

    req++; // DAP index
    uint32_t request_count = static_cast<uint32_t>(req[0]) |
                             (static_cast<uint32_t>(req[1]) << 8);
    req += 2;

    if (request_count == 0) {
        goto done;
    }

    {
        const uint32_t request_value = *req++;

        if ((request_value & DAP_TRANSFER_RnW) != 0) {
            if ((request_value & DAP_TRANSFER_APnDP) != 0) {
                // Post the first AP read.
                response_value = swd_transfer_retry(request_value, nullptr);
                if (response_value != DAP_TRANSFER_OK) {
                    goto done;
                }
            }

            while (request_count-- != 0) {
                uint32_t value = request_value;
                if ((request_count == 0) && ((request_value & DAP_TRANSFER_APnDP) != 0)) {
                    value = DP_RDBUFF | DAP_TRANSFER_RnW;
                }
                uint32_t data = 0;
                response_value = swd_transfer_retry(value, &data);
                if (response_value != DAP_TRANSFER_OK) {
                    goto done;
                }
                put32(resp, data);
                resp += 4;
                response_count++;
            }
        } else {
            while (request_count-- != 0) {
                uint32_t data = le32(req);
                req += 4;
                response_value = swd_transfer_retry(request_value, &data);
                if (response_value != DAP_TRANSFER_OK) {
                    goto done;
                }
                response_count++;
            }
            response_value = swd_transfer_retry(DP_RDBUFF | DAP_TRANSFER_RnW, nullptr);
        }
    }

done:
    response_head[0] = static_cast<uint8_t>(response_count);
    response_head[1] = static_cast<uint8_t>(response_count >> 8);
    response_head[2] = response_value;

    return static_cast<uint32_t>(resp - response_head);
}

uint32_t Dap::dummy_transfer(const uint8_t *req, uint8_t *resp)
{
    const uint8_t *request_head = req;

    req++; // DAP index
    uint32_t request_count = *req++;

    for (; request_count != 0; request_count--) {
        const uint32_t request_value = *req++;
        if ((request_value & DAP_TRANSFER_RnW) != 0) {
            if ((request_value & DAP_TRANSFER_MATCH_VALUE) != 0) {
                req += 4;
            }
        } else {
            req += 4;
        }
    }

    resp[0] = 0; // response count
    resp[1] = 0; // response value

    return (static_cast<uint32_t>(req - request_head) << 16) | 2u;
}

uint32_t Dap::transfer(const uint8_t *req, uint8_t *resp)
{
    if (debug_port_ == DAP_PORT_SWD) {
        return transfer_swd(req, resp);
    }
    return dummy_transfer(req, resp);
}

uint32_t Dap::transfer_block(const uint8_t *req, uint8_t *resp)
{
    uint32_t num;

    if (debug_port_ == DAP_PORT_SWD) {
        num = transfer_block_swd(req, resp);
    } else {
        resp[0] = 0;
        resp[1] = 0;
        resp[2] = 0;
        num = 3;
    }

    if ((req[3] & DAP_TRANSFER_RnW) != 0) {
        num |= 4u << 16;
    } else {
        const uint32_t count = static_cast<uint32_t>(req[1]) |
                               (static_cast<uint32_t>(req[2]) << 8);
        num |= (4u + count * 4u) << 16;
    }

    return num;
}

uint32_t Dap::process_command(const uint8_t *request, uint8_t *response)
{
    const uint8_t command = request[0];

    response[0] = command;
    const uint8_t *req = request + 1;
    uint8_t *resp = response + 1;
    uint32_t num;

    bool temporary_probe_lease = false;
    if (!probe_owned_ && command_uses_probe(command)) {
        if (!probe_.try_acquire(this)) {
            num = probe_busy_response(command, req, resp);
            return (1u << 16) + 1u + num;
        }
        temporary_probe_lease = true;
        if (!probe_.init(this)) {
            probe_.deinit(this);
            probe_.release(this);
            num = probe_busy_response(command, req, resp);
            return (1u << 16) + 1u + num;
        }
    }

    switch (command) {
    case ID_DAP_Info:
        num = info(req[0], resp + 1);
        resp[0] = static_cast<uint8_t>(num);
        return (2u << 16) | (2u + num);

    case ID_DAP_HostStatus:
        num = host_status(req, resp);
        break;
    case ID_DAP_Connect:
        num = connect(req, resp);
        break;
    case ID_DAP_Disconnect:
        num = disconnect(resp);
        break;
    case ID_DAP_Delay:
        num = delay(req, resp);
        break;
    case ID_DAP_ResetTarget:
        num = reset_target(resp);
        break;
    case ID_DAP_SWJ_Pins:
        num = swj_pins(req, resp);
        break;
    case ID_DAP_SWJ_Clock:
        num = swj_clock(req, resp);
        break;
    case ID_DAP_SWJ_Sequence:
        num = swj_sequence(req, resp);
        break;
    case ID_DAP_SWD_Configure:
        num = swd_configure(req, resp);
        break;
    case ID_DAP_SWD_Sequence:
        num = swd_sequence(req, resp);
        break;
    case ID_DAP_TransferConfigure:
        num = transfer_configure(req, resp);
        break;
    case ID_DAP_Transfer:
        num = transfer(req, resp);
        break;
    case ID_DAP_TransferBlock:
        num = transfer_block(req, resp);
        break;
    case ID_DAP_WriteABORT:
        num = write_abort(req, resp);
        break;

    case ID_DAP_JTAG_Sequence:
    case ID_DAP_JTAG_Configure:
    case ID_DAP_JTAG_IDCODE:
        // JTAG is not wired up on this probe.
        resp[0] = DAP_ERROR;
        num = 1;
        break;

    default:
        response[0] = ID_DAP_Invalid;
        return (1u << 16) | 1u;
    }

    if (temporary_probe_lease) {
        probe_.release(this);
    }
    return (1u << 16) + 1u + num;
}

uint32_t Dap::execute_command(const uint8_t *request, uint8_t *response)
{
    if (request[0] != ID_DAP_ExecuteCommands) {
        return process_command(request, response);
    }

    const uint32_t count = request[1];
    response[0] = ID_DAP_ExecuteCommands;
    response[1] = static_cast<uint8_t>(count);

    uint32_t total = (2u << 16) | 2u;
    const uint8_t *req = request + 2;
    uint8_t *resp = response + 2;

    for (uint32_t i = 0; i < count; i++) {
        const uint32_t num = process_command(req, resp);
        total += num;
        req += static_cast<uint16_t>(num >> 16);
        resp += static_cast<uint16_t>(num);
    }

    return total;
}

} // namespace rtslink
