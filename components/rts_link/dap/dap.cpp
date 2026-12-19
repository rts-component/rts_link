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

inline uint32_t pack_lengths(size_t consumed, size_t written)
{
    return (static_cast<uint32_t>(consumed) << 16) |
           static_cast<uint32_t>(written);
}

// Error payload: a single DAP_ERROR status byte. Handlers return the request
// bytes they consumed so ExecuteCommands can move on to the next command.
inline uint32_t error_result(size_t consumed, uint8_t *resp, size_t resp_capacity)
{
    if (resp_capacity >= 1) {
        resp[0] = DAP_ERROR;
        return pack_lengths(consumed, 1);
    }
    return pack_lengths(consumed, 0);
}

inline uint8_t string_info(const char *str, uint8_t *out, size_t capacity)
{
    if (str == nullptr || str[0] == '\0' || capacity == 0) {
        return 0;
    }
    // CMSIS-DAP includes the terminating null in the reported length.
    size_t length = std::strlen(str) + 1;
    if (length > 255) {
        length = 255;
    }
    if (length > capacity) {
        length = capacity;
    }
    std::memcpy(out, str, length);
    out[length - 1] = '\0';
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

// The bit-banged probe tops out around 10 MHz. Clamping here also keeps the
// delay computation in the port free of 32-bit overflows for hostile values.
constexpr uint32_t kMinSwjClockHz = 1000u;
constexpr uint32_t kMaxSwjClockHz = 50u * 1000u * 1000u;

// SWJ_Sequence request payload: count byte followed by count/8 data bytes.
bool scan_swj_sequence(const uint8_t *req, size_t req_size, size_t &consumed)
{
    if (req_size < 1) {
        return false;
    }
    uint32_t count = req[0];
    if (count == 0) {
        count = 256;
    }
    const size_t bytes = (count + 7u) >> 3;
    if (req_size - 1 < bytes) {
        return false;
    }
    consumed = 1 + bytes;
    return true;
}

// DAP_SWD_Sequence payload: sequence count, then {info, [output data]} entries.
// Outputs `consumed` (request bytes) and `response_bytes` (status + DIN bytes).
bool scan_swd_sequence(const uint8_t *req, size_t req_size,
                       size_t &consumed, size_t &response_bytes)
{
    if (req_size < 1) {
        return false;
    }
    const uint32_t sequence_count = req[0];
    size_t pos = 1;
    size_t bytes = 1;
    for (uint32_t i = 0; i < sequence_count; ++i) {
        if (pos >= req_size) {
            return false;
        }
        const uint8_t info = req[pos++];
        uint32_t bits = info & SWD_SEQUENCE_CLK;
        if (bits == 0) {
            bits = 64;
        }
        const size_t data_bytes = (bits + 7u) / 8u;
        if ((info & SWD_SEQUENCE_DIN) != 0) {
            bytes += data_bytes;
        } else {
            if (req_size - pos < data_bytes) {
                return false;
            }
            pos += data_bytes;
        }
    }
    consumed = pos;
    response_bytes = bytes;
    return true;
}

// DAP_Transfer payload: DAP index, transfer count and the transfer list.
// Outputs the request bytes consumed and an upper bound of the response bytes
// (header, one data word per read and one timestamp word per timestamped op).
bool scan_transfer_requests(const uint8_t *req, size_t req_size,
                            size_t &consumed, size_t &response_bytes)
{
    if (req_size < 2) {
        return false;
    }
    const uint32_t count = req[1];
    size_t pos = 2;
    size_t bytes = 2;
    for (uint32_t i = 0; i < count; ++i) {
        if (pos >= req_size) {
            return false;
        }
        const uint8_t value = req[pos++];
        if ((value & DAP_TRANSFER_RnW) != 0) {
            bytes += 4;
            if ((value & DAP_TRANSFER_MATCH_VALUE) != 0) {
                if (req_size - pos < 4) {
                    return false;
                }
                pos += 4;
            }
        } else {
            if (req_size - pos < 4) {
                return false;
            }
            pos += 4;
        }
        if ((value & DAP_TRANSFER_TIMESTAMP) != 0) {
            bytes += 4;
        }
    }
    consumed = pos;
    response_bytes = bytes;
    return true;
}

// DAP_TransferBlock payload: DAP index, 16-bit count, request byte and, for
// writes, count 32-bit data words.
bool scan_transfer_block(const uint8_t *req, size_t req_size,
                         size_t &consumed, size_t &response_bytes)
{
    if (req_size < 4) {
        return false;
    }
    const uint32_t count = static_cast<uint32_t>(req[1]) |
                           (static_cast<uint32_t>(req[2]) << 8);
    const uint8_t value = req[3];
    const bool read = (value & DAP_TRANSFER_RnW) != 0;
    size_t need = 4;
    if (!read) {
        need += static_cast<size_t>(count) * 4u;
        if (req_size < need) {
            return false;
        }
    }
    consumed = need;
    response_bytes = read ? (3u + static_cast<size_t>(count) * 4u) : 3u;
    return true;
}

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
                                  size_t req_size, uint8_t *resp,
                                  size_t resp_capacity) const
{
    switch (command) {
    case ID_DAP_WriteABORT:
        return error_result((req_size < 5) ? req_size : 5, resp, resp_capacity);
    case ID_DAP_Delay:
        return error_result((req_size < 2) ? req_size : 2, resp, resp_capacity);
    case ID_DAP_ResetTarget:
        if (resp_capacity >= 2) {
            resp[0] = DAP_ERROR;
            resp[1] = 0;
            return pack_lengths(0, 2);
        }
        return error_result(0, resp, resp_capacity);
    case ID_DAP_SWJ_Pins:
        if (req_size < 6) {
            return error_result(req_size, resp, resp_capacity);
        }
        if (resp_capacity < 1) {
            return pack_lengths(6, 0);
        }
        // SWJ_Pins has no status byte to report that the Probe is busy.
        resp[0] = 0;
        return pack_lengths(6, 1);
    case ID_DAP_SWJ_Clock:
        return error_result((req_size < 4) ? req_size : 4, resp, resp_capacity);
    case ID_DAP_SWJ_Sequence: {
        size_t consumed = 0;
        if (!scan_swj_sequence(req, req_size, consumed)) {
            return error_result(req_size, resp, resp_capacity);
        }
        return error_result(consumed, resp, resp_capacity);
    }
    case ID_DAP_SWD_Configure:
        return error_result((req_size < 1) ? req_size : 1, resp, resp_capacity);
    case ID_DAP_SWD_Sequence: {
        size_t consumed = 0;
        size_t bytes = 0;
        if (!scan_swd_sequence(req, req_size, consumed, bytes)) {
            return error_result(req_size, resp, resp_capacity);
        }
        if (bytes <= resp_capacity) {
            resp[0] = DAP_ERROR;
            if (bytes > 1) {
                std::memset(resp + 1, 0, bytes - 1);
            }
            return pack_lengths(consumed, bytes);
        }
        return error_result(consumed, resp, resp_capacity);
    }
    case ID_DAP_TransferConfigure:
        return error_result((req_size < 5) ? req_size : 5, resp, resp_capacity);
    case ID_DAP_Transfer: {
        size_t consumed = 0;
        size_t bytes = 0;
        if (!scan_transfer_requests(req, req_size, consumed, bytes)) {
            consumed = req_size;
        }
        if (resp_capacity >= 2) {
            resp[0] = 0;
            resp[1] = DAP_TRANSFER_ERROR;
            return pack_lengths(consumed, 2);
        }
        return pack_lengths(consumed, 0);
    }
    case ID_DAP_TransferBlock: {
        size_t consumed = 0;
        size_t bytes = 0;
        if (!scan_transfer_block(req, req_size, consumed, bytes)) {
            consumed = req_size;
        }
        if (resp_capacity >= 3) {
            resp[0] = 0;
            resp[1] = 0;
            resp[2] = DAP_TRANSFER_ERROR;
            return pack_lengths(consumed, 3);
        }
        return pack_lengths(consumed, 0);
    }
    default:
        return error_result(req_size, resp, resp_capacity);
    }
}

uint32_t Dap::info(uint8_t id, uint8_t *out, size_t capacity)
{
    switch (id) {
    case DAP_ID_VENDOR:
        return string_info(info_.vendor, out, capacity);
    case DAP_ID_PRODUCT:
        return string_info(info_.product, out, capacity);
    case DAP_ID_SER_NUM:
        return string_info(info_.serial, out, capacity);
    case DAP_ID_CMSIS_DAP_VER:
        return string_info(info_.version, out, capacity);
    case DAP_ID_PRODUCT_FW_VER:
        return string_info(info_.version, out, capacity);
    case DAP_ID_CAPABILITIES:
        if (capacity < 1) {
            return 0;
        }
        // SWD, Atomic Commands (Queue/Execute), Timestamp.
        out[0] = (1u << 0) | (1u << 4) | (1u << 5);
        return 1;
    case DAP_ID_TIMESTAMP_CLOCK:
        if (capacity < 4) {
            return 0;
        }
        put32(out, 1000u);
        return 4;
    case DAP_ID_PACKET_COUNT:
        if (capacity < 1) {
            return 0;
        }
        out[0] = DAP_PACKET_COUNT;
        return 1;
    case DAP_ID_PACKET_SIZE:
        if (capacity < 2) {
            return 0;
        }
        out[0] = static_cast<uint8_t>(DAP_PACKET_SIZE);
        out[1] = static_cast<uint8_t>(DAP_PACKET_SIZE >> 8);
        return 2;
    default:
        return 0;
    }
}

uint32_t Dap::host_status(const uint8_t *req, size_t req_size,
                          uint8_t *resp, size_t resp_capacity)
{
    if (req_size < 1) {
        return error_result(req_size, resp, resp_capacity);
    }
    if (resp_capacity < 1) {
        return pack_lengths(1, 0);
    }
    switch (req[0]) {
    case DAP_DEBUGGER_CONNECTED:
    case DAP_TARGET_RUNNING:
        resp[0] = DAP_OK;
        break;
    default:
        resp[0] = DAP_ERROR;
        break;
    }
    return pack_lengths(1, 1);
}

uint32_t Dap::connect(const uint8_t *req, size_t req_size,
                      uint8_t *resp, size_t resp_capacity)
{
    if (req_size < 1) {
        return error_result(req_size, resp, resp_capacity);
    }
    if (resp_capacity < 1) {
        return pack_lengths(1, 0);
    }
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
    return pack_lengths(1, 1);
}

uint32_t Dap::disconnect(const uint8_t *req, size_t req_size,
                         uint8_t *resp, size_t resp_capacity)
{
    (void)req;
    (void)req_size;
    if (resp_capacity < 1) {
        return pack_lengths(0, 0);
    }
    debug_port_ = DAP_PORT_DISABLED;
    if (probe_owned_) {
        probe_.deinit(this);
        probe_.release(this);
        probe_owned_ = false;
    }
    resp[0] = DAP_OK;
    return pack_lengths(0, 1);
}

uint32_t Dap::write_abort(const uint8_t *req, size_t req_size,
                          uint8_t *resp, size_t resp_capacity)
{
    if (req_size < 5) {
        return error_result(req_size, resp, resp_capacity);
    }
    uint32_t data = le32(req + 1);
    probe_.swd_transfer(DP_ABORT, &data);
    if (resp_capacity < 1) {
        return pack_lengths(5, 0);
    }
    resp[0] = DAP_OK;
    return pack_lengths(5, 1);
}

uint32_t Dap::delay(const uint8_t *req, size_t req_size,
                    uint8_t *resp, size_t resp_capacity)
{
    if (req_size < 2) {
        return error_result(req_size, resp, resp_capacity);
    }
    uint32_t us = static_cast<uint32_t>(req[0]) | (static_cast<uint32_t>(req[1]) << 8);
    probe_.delay_us(us);
    if (resp_capacity < 1) {
        return pack_lengths(2, 0);
    }
    resp[0] = DAP_OK;
    return pack_lengths(2, 1);
}

uint32_t Dap::reset_target(const uint8_t *req, size_t req_size,
                           uint8_t *resp, size_t resp_capacity)
{
    (void)req;
    (void)req_size;
    if (resp_capacity < 2) {
        return error_result(0, resp, resp_capacity);
    }
    probe_.reset_target();
    resp[0] = DAP_OK;
    resp[1] = 0; // Leave the target running.
    return pack_lengths(0, 2);
}

uint32_t Dap::swj_pins(const uint8_t *req, size_t req_size,
                       uint8_t *resp, size_t resp_capacity)
{
    if (req_size < 6) {
        return error_result(req_size, resp, resp_capacity);
    }
    if (resp_capacity < 1) {
        return pack_lengths(6, 0);
    }
    const uint8_t value = req[0];
    const uint8_t select = req[1];
    uint32_t wait_us = le32(req + 2);

    probe_.set_pins(value, select);

    if (wait_us != 0) {
        if (wait_us > 3000000u) {
            wait_us = 3000000u;
        }
        uint32_t wait_ticks = (wait_us + 999u) / 1000u;
        const uint32_t start = probe_.time_tick_ms();
        while (((probe_.read_pins() ^ value) & select) != 0) {
            if (static_cast<uint32_t>(probe_.time_tick_ms() - start) >= wait_ticks) {
                break;
            }
        }
    }

    resp[0] = probe_.read_pins();
    return pack_lengths(6, 1);
}

uint32_t Dap::swj_clock(const uint8_t *req, size_t req_size,
                        uint8_t *resp, size_t resp_capacity)
{
    if (req_size < 4) {
        return error_result(req_size, resp, resp_capacity);
    }
    if (resp_capacity < 1) {
        return pack_lengths(4, 0);
    }
    uint32_t hz = le32(req);
    if (hz == 0) {
        resp[0] = DAP_ERROR;
        return pack_lengths(4, 1);
    }
    if (hz < kMinSwjClockHz) {
        hz = kMinSwjClockHz;
    } else if (hz > kMaxSwjClockHz) {
        hz = kMaxSwjClockHz;
    }
    clock_hz_ = hz;
    clock_configured_ = true;
    probe_.set_clock(hz);
    resp[0] = DAP_OK;
    return pack_lengths(4, 1);
}

uint32_t Dap::swj_sequence(const uint8_t *req, size_t req_size,
                           uint8_t *resp, size_t resp_capacity)
{
    size_t consumed = 0;
    if (!scan_swj_sequence(req, req_size, consumed)) {
        return error_result(req_size, resp, resp_capacity);
    }
    if (resp_capacity < 1) {
        return pack_lengths(consumed, 0);
    }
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
    return pack_lengths(consumed, 1);
}

uint32_t Dap::swd_configure(const uint8_t *req, size_t req_size,
                            uint8_t *resp, size_t resp_capacity)
{
    if (req_size < 1) {
        return error_result(req_size, resp, resp_capacity);
    }
    if (resp_capacity < 1) {
        return pack_lengths(1, 0);
    }
    const uint8_t value = req[0];
    swd_config_.turnaround_cycles = static_cast<uint8_t>((value & 0x03u) + 1u);
    swd_config_.always_data_phase = (value & 0x04u) != 0;
    probe_.set_swd_config(swd_config_);
    resp[0] = DAP_OK;
    return pack_lengths(1, 1);
}

uint32_t Dap::swd_sequence(const uint8_t *req, size_t req_size,
                           uint8_t *resp, size_t resp_capacity)
{
    size_t consumed = 0;
    size_t response_bytes = 0;
    if (!scan_swd_sequence(req, req_size, consumed, response_bytes)) {
        return error_result(req_size, resp, resp_capacity);
    }
    if (response_bytes > resp_capacity) {
        // Refuse the command rather than truncating DIN data mid-sequence.
        return error_result(consumed, resp, resp_capacity);
    }

    resp[0] = DAP_OK;
    uint8_t *out = resp + 1;
    const uint8_t *cursor = req;
    uint32_t sequence_count = *cursor++;

    while (sequence_count-- != 0) {
        const uint32_t sequence_info = *cursor++;
        uint32_t bits = sequence_info & SWD_SEQUENCE_CLK;
        if (bits == 0) {
            bits = 64;
        }
        const uint32_t bytes = (bits + 7u) / 8u;

        probe_.swd_sequence(sequence_info, cursor, out);

        if (sequence_info & SWD_SEQUENCE_DIN) {
            out += bytes;
        } else {
            if (bits >= kLineResetMinBits && all_bits_set(bits, cursor)) {
                const uint8_t idle = 0x00;
                probe_.swj_sequence(kIdleCyclesAfterReset, &idle);
            }
            cursor += bytes;
        }
    }

    return pack_lengths(consumed, response_bytes);
}

uint32_t Dap::transfer_configure(const uint8_t *req, size_t req_size,
                                 uint8_t *resp, size_t resp_capacity)
{
    if (req_size < 5) {
        return error_result(req_size, resp, resp_capacity);
    }
    if (resp_capacity < 1) {
        return pack_lengths(5, 0);
    }
    swd_config_.idle_cycles = req[0];
    retry_count_ = static_cast<uint16_t>(req[1]) | (static_cast<uint16_t>(req[2]) << 8);
    match_retry_ = static_cast<uint16_t>(req[3]) | (static_cast<uint16_t>(req[4]) << 8);
    probe_.set_swd_config(swd_config_);
    resp[0] = DAP_OK;
    return pack_lengths(5, 1);
}

uint8_t Dap::swd_transfer(uint32_t request, uint32_t *data)
{
    const uint8_t ack = probe_.swd_transfer(request, data);
    if ((ack == DAP_TRANSFER_OK) && (request & DAP_TRANSFER_TIMESTAMP)) {
        last_timestamp_ = probe_.time_tick_ms();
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

    // Probe millisecond ticks are free running and wrap, so measure the elapsed time
    // with unsigned arithmetic.
    const uint32_t budget =
        (kWaitBudgetUs / 1000u) + ((kWaitBudgetUs % 1000u) != 0u);
    const uint32_t start = probe_.time_tick_ms();
    uint32_t retries = retry_count_;

    for (;;) {
        ack = swd_transfer(request, data);
        if (ack != DAP_TRANSFER_WAIT || abort_) {
            break;
        }
        if (retries != 0) {
            retries--;
        } else if (static_cast<uint32_t>(probe_.time_tick_ms() - start) >= budget) {
            break;
        }
    }

    return ack;
}

uint32_t Dap::transfer_swd(const uint8_t *req, size_t req_size,
                           uint8_t *resp, size_t resp_capacity)
{
    size_t consumed = 0;
    size_t response_bytes = 0;
    if (!scan_transfer_requests(req, req_size, consumed, response_bytes)) {
        if (resp_capacity >= 2) {
            resp[0] = 0;
            resp[1] = DAP_TRANSFER_ERROR;
            return pack_lengths(req_size, 2);
        }
        return pack_lengths(req_size, 0);
    }
    if ((response_bytes > resp_capacity) || (resp_capacity < 2)) {
        // The response would not fit in the host's packet; reject the whole
        // transfer instead of writing past the response buffer.
        if (resp_capacity >= 2) {
            resp[0] = 0;
            resp[1] = DAP_TRANSFER_ERROR;
            return pack_lengths(consumed, 2);
        }
        return pack_lengths(consumed, 0);
    }

    uint8_t *response_head = resp;
    uint32_t response_count = 0;
    uint8_t response_value = DAP_TRANSFER_OK;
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

    return pack_lengths(consumed, static_cast<uint32_t>(resp - response_head));
}

uint32_t Dap::transfer_block_swd(const uint8_t *req, size_t req_size,
                                 uint8_t *resp, size_t resp_capacity)
{
    size_t consumed = 0;
    size_t response_bytes = 0;
    if (!scan_transfer_block(req, req_size, consumed, response_bytes)) {
        if (resp_capacity >= 3) {
            resp[0] = 0;
            resp[1] = 0;
            resp[2] = DAP_TRANSFER_ERROR;
            return pack_lengths(req_size, 3);
        }
        return pack_lengths(req_size, 0);
    }
    if ((response_bytes > resp_capacity) || (resp_capacity < 3)) {
        if (resp_capacity >= 3) {
            resp[0] = 0;
            resp[1] = 0;
            resp[2] = DAP_TRANSFER_ERROR;
            return pack_lengths(consumed, 3);
        }
        return pack_lengths(consumed, 0);
    }

    uint8_t *response_head = resp;
    uint32_t response_count = 0;
    uint8_t response_value = DAP_TRANSFER_OK;
    resp += 3;

    abort_ = false;

    req++; // DAP index
    uint32_t request_count = static_cast<uint32_t>(req[0]) |
                             (static_cast<uint32_t>(req[1]) << 8);
    req += 2;

    if (request_count != 0) {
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
                if (abort_) {
                    break;
                }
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
                if (abort_) {
                    break;
                }
                uint32_t data = le32(req);
                req += 4;
                response_value = swd_transfer_retry(request_value, &data);
                if (response_value != DAP_TRANSFER_OK) {
                    goto done;
                }
                response_count++;
            }
            if (!abort_) {
                response_value = swd_transfer_retry(DP_RDBUFF | DAP_TRANSFER_RnW, nullptr);
            }
        }
    }

done:
    response_head[0] = static_cast<uint8_t>(response_count);
    response_head[1] = static_cast<uint8_t>(response_count >> 8);
    response_head[2] = response_value;

    return pack_lengths(consumed, static_cast<uint32_t>(resp - response_head));
}

uint32_t Dap::dummy_transfer(const uint8_t *req, size_t req_size,
                             uint8_t *resp, size_t resp_capacity)
{
    size_t consumed = 0;
    size_t response_bytes = 0;
    if (!scan_transfer_requests(req, req_size, consumed, response_bytes)) {
        consumed = req_size;
    }
    if (resp_capacity < 2) {
        return pack_lengths(consumed, 0);
    }
    resp[0] = 0; // response count
    resp[1] = 0; // response value
    return pack_lengths(consumed, 2);
}

uint32_t Dap::transfer(const uint8_t *req, size_t req_size,
                       uint8_t *resp, size_t resp_capacity)
{
    if (debug_port_ == DAP_PORT_SWD) {
        return transfer_swd(req, req_size, resp, resp_capacity);
    }
    return dummy_transfer(req, req_size, resp, resp_capacity);
}

uint32_t Dap::transfer_block(const uint8_t *req, size_t req_size,
                             uint8_t *resp, size_t resp_capacity)
{
    if (debug_port_ == DAP_PORT_SWD) {
        return transfer_block_swd(req, req_size, resp, resp_capacity);
    }
    size_t consumed = 0;
    size_t response_bytes = 0;
    if (!scan_transfer_block(req, req_size, consumed, response_bytes)) {
        consumed = req_size;
    }
    if (resp_capacity < 3) {
        return pack_lengths(consumed, 0);
    }
    resp[0] = 0;
    resp[1] = 0;
    resp[2] = 0;
    return pack_lengths(consumed, 3);
}

uint32_t Dap::process_command(const uint8_t *request, size_t request_length,
                              uint8_t *response, size_t response_capacity)
{
    if ((request == nullptr) || (response == nullptr) || (request_length == 0) ||
        (response_capacity < 2)) {
        return 0;
    }

    const uint8_t command = request[0];
    const uint8_t *req = request + 1;
    const size_t req_size = request_length - 1;
    uint8_t *resp = response + 1;
    const size_t resp_capacity = response_capacity - 1;

    response[0] = command;
    response[1] = DAP_ERROR;

    bool temporary_probe_lease = false;
    if (!probe_owned_ && command_uses_probe(command)) {
        if (!probe_.try_acquire(this)) {
            const uint32_t num =
                probe_busy_response(command, req, req_size, resp, resp_capacity);
            return pack_lengths(1 + static_cast<size_t>(num >> 16),
                                1 + static_cast<size_t>(num & 0xFFFFu));
        }
        temporary_probe_lease = true;
        if (!probe_.init(this)) {
            probe_.deinit(this);
            probe_.release(this);
            const uint32_t num =
                probe_busy_response(command, req, req_size, resp, resp_capacity);
            return pack_lengths(1 + static_cast<size_t>(num >> 16),
                                1 + static_cast<size_t>(num & 0xFFFFu));
        }
    }

    uint32_t num;
    switch (command) {
    case ID_DAP_Info:
        if ((req_size < 1) || (resp_capacity < 2)) {
            num = error_result(req_size, resp, resp_capacity);
            break;
        }
        resp[0] = static_cast<uint8_t>(info(req[0], resp + 1, resp_capacity - 1));
        num = pack_lengths(1, static_cast<size_t>(1) + resp[0]);
        break;

    case ID_DAP_HostStatus:
        num = host_status(req, req_size, resp, resp_capacity);
        break;
    case ID_DAP_Connect:
        num = connect(req, req_size, resp, resp_capacity);
        break;
    case ID_DAP_Disconnect:
        num = disconnect(req, req_size, resp, resp_capacity);
        break;
    case ID_DAP_Delay:
        num = delay(req, req_size, resp, resp_capacity);
        break;
    case ID_DAP_ResetTarget:
        num = reset_target(req, req_size, resp, resp_capacity);
        break;
    case ID_DAP_SWJ_Pins:
        num = swj_pins(req, req_size, resp, resp_capacity);
        break;
    case ID_DAP_SWJ_Clock:
        num = swj_clock(req, req_size, resp, resp_capacity);
        break;
    case ID_DAP_SWJ_Sequence:
        num = swj_sequence(req, req_size, resp, resp_capacity);
        break;
    case ID_DAP_SWD_Configure:
        num = swd_configure(req, req_size, resp, resp_capacity);
        break;
    case ID_DAP_SWD_Sequence:
        num = swd_sequence(req, req_size, resp, resp_capacity);
        break;
    case ID_DAP_TransferConfigure:
        num = transfer_configure(req, req_size, resp, resp_capacity);
        break;
    case ID_DAP_Transfer:
        num = transfer(req, req_size, resp, resp_capacity);
        break;
    case ID_DAP_TransferBlock:
        num = transfer_block(req, req_size, resp, resp_capacity);
        break;
    case ID_DAP_WriteABORT:
        num = write_abort(req, req_size, resp, resp_capacity);
        break;

    case ID_DAP_JTAG_Sequence:
    case ID_DAP_JTAG_Configure:
    case ID_DAP_JTAG_IDCODE:
        // JTAG is not wired up on this probe.
        num = error_result(req_size, resp, resp_capacity);
        break;

    default:
        response[0] = ID_DAP_Invalid;
        return pack_lengths(1, 1);
    }

    if (temporary_probe_lease) {
        probe_.deinit(this);
        probe_.release(this);
    }
    return pack_lengths(1 + static_cast<size_t>(num >> 16),
                        1 + static_cast<size_t>(num & 0xFFFFu));
}

uint32_t Dap::execute_command(const uint8_t *request, size_t request_length,
                              uint8_t *response, size_t response_capacity)
{
    if ((request == nullptr) || (response == nullptr) || (request_length == 0) ||
        (response_capacity < 2)) {
        return 0;
    }

    const uint8_t command = request[0];
    if ((command != ID_DAP_ExecuteCommands) && (command != ID_DAP_QueueCommands)) {
        return process_command(request, request_length, response, response_capacity);
    }

    response[0] = ID_DAP_ExecuteCommands;
    response[1] = 0;
    if (request_length < 2) {
        return pack_lengths(request_length, 2);
    }

    const uint32_t count = request[1];
    size_t req_pos = 2;
    size_t resp_pos = 2;
    uint32_t executed = 0;

    for (uint32_t i = 0; i < count; ++i) {
        if (req_pos >= request_length) {
            break;
        }
        // Every sub-response needs at least its command byte and one status
        // byte. If the packet is full, report how many commands were answered.
        if (response_capacity - resp_pos < 2) {
            break;
        }
        const uint32_t num = process_command(request + req_pos,
                                             request_length - req_pos,
                                             response + resp_pos,
                                             response_capacity - resp_pos);
        if (num == 0) {
            break;
        }
        const size_t consumed = num >> 16;
        const size_t produced = num & 0xFFFFu;
        req_pos += consumed;
        resp_pos += produced;
        executed++;
        if (consumed == 0) {
            break;
        }
    }

    response[1] = static_cast<uint8_t>(executed);
    return pack_lengths(req_pos, resp_pos);
}

} // namespace rtslink
