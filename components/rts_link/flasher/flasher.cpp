#include "flasher.h"

#include "swdhost.h"
#include "flm.h"
#include "firmware_image.h"

#include <esp_log.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>

namespace rtslink {
namespace {

const char *kTag = "flasher";

// Firmware is streamed page by page: an image can be several megabytes and the
// device must not hold it in RAM. Every source exposes the same view — a list
// of address/length regions that can be read at any offset.

// RAM reserved after the algorithm blob for its page buffer and stack.
constexpr uint32_t kAlgoStackSize = 1024;
constexpr uint32_t kAlgoMaxPageSize = 4096;

// The descriptor's own timeouts are used when they exceed these floors, and a
// cap keeps a bogus descriptor value from blocking the console forever.
constexpr uint32_t kAlgoInitTimeoutMs = 5000;
constexpr uint32_t kAlgoEraseTimeoutMs = 20000;
constexpr uint32_t kAlgoProgramTimeoutMs = 5000;
// Verify reads the flash back through the controller, so it is not slower than
// programming the same page.
constexpr uint32_t kAlgoVerifyTimeoutMs = 5000;
constexpr uint32_t kAlgoMaxTimeoutMs = 120000;

uint32_t timeout_with_floor(uint32_t configured_ms, uint32_t floor_ms)
{
    uint32_t timeout = (configured_ms > floor_ms) ? configured_ms : floor_ms;
    if (timeout > kAlgoMaxTimeoutMs) {
        timeout = kAlgoMaxTimeoutMs;
    }
    return timeout;
}

// A fragmented .hex can carry dozens of blocks; the log only needs a sample.
constexpr size_t kImageRegionsLogged = 8;

// Both arguments of flash() are files with a fixed role, so the extension is
// checked up front: passing them in the wrong order then fails with a clear
// message instead of "cannot use firmware" pointing at the FLM.
bool has_extension(const char *path, const char *upper, const char *lower)
{
    if (path == nullptr) return false;
    const size_t length = std::strlen(path);
    if (length < 4) return false;
    return (std::strcmp(path + length - 4, upper) == 0) ||
           (std::strcmp(path + length - 4, lower) == 0);
}

bool flm_extension_supported(const char *path)
{
    return has_extension(path, ".FLM", ".flm");
}

bool firmware_extension_supported(const char *path)
{
    return FirmwareImage::supports(path);
}

uint32_t elapsed_ms(
    std::chrono::steady_clock::time_point start,
    std::chrono::steady_clock::time_point now)
{
    return static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count());
}

uint32_t align_up(uint32_t value, uint32_t alignment)
{
    return (value + alignment - 1u) & ~(alignment - 1u);
}

// Runs a Keil flash algorithm inside the target's RAM.
//
// The blob is position dependent (its data symbols are linked to the address it
// declares), so it is copied to blob_address() and executed from there. The call
// ends with a BKPT at the blob start: the loader puts that address in LR, the
// algorithm's final BX LR lands on it, and the core halts with the result in R0.
// This is the same protocol DAPLink uses; R0..R3 carry the arguments and R9 the
// static base for algorithms built position independent.
class AlgorithmRunner {
public:
    AlgorithmRunner(SwdHost &host, const FlmImage &flm) : host_(host), flm_(flm) {}

    // Uploads the blob, sets up the RAM buffer/stack and halts the core.
    bool prepare();

    bool init();
    bool uninit();
    bool erase_sector(uint32_t address);
    bool program_page(uint32_t address);
    // Verify(adr, sz, buf) from the algorithm; not every FLM exports it.
    bool supports_verify() const { return flm_.verify() != 0; }
    bool verify_page(uint32_t address, uint32_t size);

    uint32_t buffer() const { return buffer_; }
    uint32_t page_size() const { return page_size_; }
    uint8_t empty_value() const { return flm_.empty_value(); }

    uint32_t sector_start(uint32_t address) const;
    uint32_t sector_size(uint32_t address) const;

private:
    bool call(uint32_t entry, uint32_t arg0, uint32_t arg1, uint32_t arg2,
              uint32_t timeout_ms, uint32_t &result);
    bool check(const char *step, uint32_t entry, uint32_t arg0, uint32_t arg1,
               uint32_t arg2, uint32_t timeout_ms);

    SwdHost &host_;
    const FlmImage &flm_;
    uint32_t page_size_ = 0;
    uint32_t buffer_ = 0;
    uint32_t stack_top_ = 0;
    uint32_t static_base_ = 0;
    uint32_t breakpoint_ = 0;
};

bool AlgorithmRunner::prepare()
{
    const std::vector<uint8_t> &blob = flm_.blob();
    if (blob.empty() || flm_.page_size() == 0 ||
        flm_.page_size() > kAlgoMaxPageSize) {
        return false;
    }

    page_size_ = flm_.page_size();
    static_base_ = flm_.static_base();
    // The complete blob (32-byte trampoline + PrgCode + PrgData) owns the
    // space through blob().size().  Place the page buffer after that complete,
    // aligned image, never at R9/static_base, and keep stack below SP top.
    const uint64_t blob_end = static_cast<uint64_t>(flm_.blob_address()) + blob.size();
    buffer_ = align_up(static_cast<uint32_t>(blob_end), 16u);
    const uint64_t stack_top64 = static_cast<uint64_t>(buffer_) + page_size_ + kAlgoStackSize;
    if (blob_end > 0xFFFFFFFFu || buffer_ < flm_.blob_address() ||
        stack_top64 > 0xFFFFFFFFu) {
        return false;
    }
    stack_top_ = align_up(static_cast<uint32_t>(stack_top64), 8u);
    breakpoint_ = flm_.blob_address(); // first half-word of the blob is BKPT 0

    // Stop the core before touching its RAM: a running application keeps using
    // the same memory and would overwrite the algorithm while it is uploaded.
    if (host_.halt() != HostStatus::Ok) {
        return false;
    }

    // Upload once and prove it: a corrupted word makes the algorithm hang
    // instead of returning an error, so the read-back is the only cheap way to
    // tell the difference.
    if (host_.write_memory(flm_.blob_address(), blob.data(), blob.size()) !=
        HostStatus::Ok) {
        ESP_LOGE(kTag, "flash algorithm upload at 0x%08X failed",
                 static_cast<unsigned>(flm_.blob_address()));
        return false;
    }

    // Read the upload back: a single corrupted word makes the algorithm hang
    // instead of returning an error, so check it here where the cost is a
    // one-off transfer of a couple of KiB.
    std::unique_ptr<uint8_t[]> echo(new (std::nothrow) uint8_t[blob.size()]);
    if (!echo) {
        return false;
    }
    const HostStatus read_status =
        host_.read_memory(flm_.blob_address(), echo.get(), blob.size());
    if (read_status != HostStatus::Ok) {
        ESP_LOGE(kTag, "flash algorithm upload at 0x%08X could not be read back (%d)",
                 static_cast<unsigned>(flm_.blob_address()),
                 static_cast<int>(read_status));
        return false;
    }

    const bool uploaded = std::memcmp(echo.get(), blob.data(), blob.size()) == 0;
    if (!uploaded) {
        size_t mismatch = blob.size();
        size_t bad_words = 0;
        for (size_t i = 0; i < blob.size(); ++i) {
            if (echo[i] != blob[i]) {
                if (mismatch == blob.size()) {
                    mismatch = i;
                }
                if ((i % 4u) == 0u) {
                    ++bad_words;
                }
            }
        }
        ESP_LOGE(kTag, "flash algorithm upload at 0x%08X did not verify "
                 "(first mismatch %u of %u, %u bad words)",
                 static_cast<unsigned>(flm_.blob_address()),
                 static_cast<unsigned>(mismatch),
                 static_cast<unsigned>(blob.size()),
                 static_cast<unsigned>(bad_words));
        if (mismatch < blob.size()) {
            const size_t word = mismatch & ~static_cast<size_t>(3u);
            const size_t span = ((blob.size() - word) < 4u) ? (blob.size() - word) : 4u;
            uint32_t expected = 0;
            uint32_t actual = 0;
            std::memcpy(&expected, &blob[word], span);
            std::memcpy(&actual, &echo[word], span);
            ESP_LOGE(kTag, "  word at offset %u: expected 0x%08X, read 0x%08X",
                     static_cast<unsigned>(word), static_cast<unsigned>(expected),
                     static_cast<unsigned>(actual));
        }
        return false;
    }
    return true;
}

bool AlgorithmRunner::call(uint32_t entry, uint32_t arg0, uint32_t arg1,
                           uint32_t arg2, uint32_t timeout_ms,
                           uint32_t &result)
{
    if (entry == 0) {
        return false;
    }

    auto write_reg = [&](CoreReg reg, uint32_t value) -> bool {
        const HostStatus status = host_.write_core_register(reg, value);
        if (status != HostStatus::Ok) {
            ESP_LOGE(kTag, "flash algorithm at 0x%08X: write reg %u failed (%d)",
                     static_cast<unsigned>(entry), static_cast<unsigned>(reg),
                     static_cast<int>(status));
            return false;
        }
        return true;
    };

    if (!write_reg(CoreReg::R0, arg0) ||
        !write_reg(CoreReg::R1, arg1) ||
        !write_reg(CoreReg::R2, arg2) ||
        !write_reg(CoreReg::R3, 0) ||
        !write_reg(CoreReg::R9, static_base_) ||
        !write_reg(CoreReg::Sp, stack_top_) ||
        !write_reg(CoreReg::Lr, breakpoint_ | 1u) ||
        !write_reg(CoreReg::Pc, entry | 1u) ||
        // Thumb state; the algorithm is always Thumb code.
        !write_reg(CoreReg::Xpsr, 0x01000000u)) {
        return false;
    }

    const HostStatus halt_status = host_.halt_masked();
    if (halt_status != HostStatus::Ok) {
        ESP_LOGE(kTag, "flash algorithm at 0x%08X: halt_masked failed (%d)",
                 static_cast<unsigned>(entry), static_cast<int>(halt_status));
        return false;
    }
    const HostStatus resume_status = host_.resume_masked();
    if (resume_status != HostStatus::Ok) {
        ESP_LOGE(kTag, "flash algorithm at 0x%08X: resume_masked failed (%d)",
                 static_cast<unsigned>(entry), static_cast<int>(resume_status));
        return false;
    }

    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    bool halted = false;
    while (std::chrono::steady_clock::now() < deadline) {
        const HostStatus poll_status = host_.is_halted(halted);
        if (poll_status != HostStatus::Ok) {
            ESP_LOGE(kTag, "flash algorithm at 0x%08X: status poll failed (%d)",
                     static_cast<unsigned>(entry), static_cast<int>(poll_status));
            return false;
        }
        if (halted) {
            break;
        }
    }

    // Stop with interrupts unmasked again, whatever happened above.
    host_.halt();
    if (!halted) {
        uint32_t pc = 0;
        host_.read_core_register(CoreReg::Pc, pc);
        ESP_LOGE(kTag, "flash algorithm at 0x%08X did not reach the breakpoint (pc=0x%08X)",
                 static_cast<unsigned>(entry), static_cast<unsigned>(pc));
        return false;
    }

    const HostStatus result_status = host_.read_core_register(CoreReg::R0, result);
    if (result_status != HostStatus::Ok) {
        ESP_LOGE(kTag, "flash algorithm at 0x%08X: read R0 failed (%d)",
                 static_cast<unsigned>(entry), static_cast<int>(result_status));
        return false;
    }
    return true;
}

// Keil algorithms return 0 on success.
bool AlgorithmRunner::check(const char *step, uint32_t entry, uint32_t arg0,
                            uint32_t arg1, uint32_t arg2, uint32_t timeout_ms)
{
    uint32_t result = 0;
    if (!call(entry, arg0, arg1, arg2, timeout_ms, result)) {
        ESP_LOGE(kTag, "flash algorithm %s did not complete", step);
        return false;
    }
    if (result != 0) {
        ESP_LOGE(kTag, "flash algorithm %s failed: 0x%08X", step,
                 static_cast<unsigned>(result));
        return false;
    }
    return true;
}

bool AlgorithmRunner::init()
{
    // Init(adr, clk, fnc) with fnc = 1: prepare for erase and program.
    return check("Init", flm_.init(), flm_.device_address(), 0, 1,
                 kAlgoInitTimeoutMs);
}

bool AlgorithmRunner::uninit()
{
    return check("UnInit", flm_.uninit(), 3, 0, 0, kAlgoInitTimeoutMs);
}

bool AlgorithmRunner::erase_sector(uint32_t address)
{
    const uint32_t timeout =
        timeout_with_floor(flm_.erase_timeout_ms(), kAlgoEraseTimeoutMs);
    return check("EraseSector", flm_.erase_sector(), address, 0, 0, timeout);
}

bool AlgorithmRunner::program_page(uint32_t address)
{
    // ProgramPage(adr, sz, buf) — buf already holds the staged page.
    const uint32_t timeout =
        timeout_with_floor(flm_.program_timeout_ms(), kAlgoProgramTimeoutMs);
    return check("ProgramPage", flm_.program_page(), address, page_size_, buffer_,
                 timeout);
}

bool AlgorithmRunner::verify_page(uint32_t address, uint32_t size)
{
    // Verify(adr, sz, buf) — same argument layout as ProgramPage, buf already
    // holds the expected contents.
    const uint32_t timeout =
        timeout_with_floor(flm_.program_timeout_ms(), kAlgoVerifyTimeoutMs);
    return check("Verify", flm_.verify(), address, size, buffer_, timeout);
}

uint32_t AlgorithmRunner::sector_start(uint32_t address) const
{
    for (const FlashSector &sector : flm_.sectors()) {
        if (address - sector.address < sector.size) {
            return sector.address;
        }
    }
    // Uniform devices may ship without a sector table; the page is then the
    // erase unit.
    const uint32_t base = flm_.device_address();
    if (address < base) {
        return base;
    }
    return base + ((address - base) / page_size_) * page_size_;
}

uint32_t AlgorithmRunner::sector_size(uint32_t address) const
{
    for (const FlashSector &sector : flm_.sectors()) {
        if (address - sector.address < sector.size) {
            return sector.size;
        }
    }
    return page_size_;
}

void set_failure(FlasherState &state, Phase phase, Error error)
{
    state.phase = phase;
    state.error = error;
}

void update_elapsed(FlasherState &state,
                    std::chrono::steady_clock::time_point started_at)
{
    state.elapsed_ms = elapsed_ms(
        started_at, std::chrono::steady_clock::now());
}

void update_progress(FlasherState &state,
                     std::chrono::steady_clock::time_point started_at,
                     uint32_t from, uint32_t to, size_t completed, size_t total)
{
    state.progress = (total == 0) ? to :
        static_cast<uint8_t>(from + (completed * (to - from)) / total);
    update_elapsed(state, started_at);
}

bool load_inputs(const char *flm_path, const char *firmware_path,
                 FlasherState &state, FlmImage &flm, FirmwareImage &source)
{
    if (flm_path == nullptr) {
        set_failure(state, Phase::LoadingFlm, Error::FlmFileNotFound);
        return false;
    }

    state.phase = Phase::LoadingFlm;
    FILE *file = std::fopen(flm_path, "rb");
    if (file == nullptr) {
        set_failure(state, Phase::LoadingFlm, Error::FlmFileNotFound);
        return false;
    }
    std::fclose(file);
    if (!flm.load(flm_path)) {
        set_failure(state, Phase::Parsing, Error::FlmParseFailed);
        return false;
    }

    if (firmware_path == nullptr) {
        set_failure(state, Phase::LoadingFirmware, Error::FirmwareFileNotFound);
        return false;
    }

    state.phase = Phase::LoadingFirmware;
    file = std::fopen(firmware_path, "rb");
    if (file == nullptr) {
        set_failure(state, Phase::LoadingFirmware, Error::FirmwareFileNotFound);
        return false;
    }
    std::fclose(file);

    state.phase = Phase::Parsing;
    if (!source.load(firmware_path)) {
        set_failure(state, Phase::Parsing, Error::FirmwareParseFailed);
        return false;
    }
    return true;
}

bool erase_image(const FirmwareImage &source, AlgorithmRunner &algorithm,
                 const std::atomic<bool> &cancel_requested, FlasherState &state,
                 std::chrono::steady_clock::time_point started_at, size_t total)
{
    state.phase = Phase::Erasing;
    size_t completed = 0;
    for (size_t region = 0; region < source.region_count(); ++region) {
        const uint32_t address = source.region_address(region);
        const uint32_t size = source.region_size(region);

        if (address > 0xFFFFFFFFu - size + 1u) {
            set_failure(state, Phase::Erasing, Error::EraseFailed);
            return false;
        }
        const uint64_t region_end = static_cast<uint64_t>(address) + size;
        for (uint32_t done = 0; done < size; ) {
            if (cancel_requested.load()) {
                set_failure(state, Phase::Cancelled, Error::Cancelled);
                return false;
            }

            const uint64_t current64 = static_cast<uint64_t>(address) + done;
            if (current64 >= region_end) {
                set_failure(state, Phase::Erasing, Error::EraseFailed);
                return false;
            }
            const uint32_t current = static_cast<uint32_t>(current64);
            const uint32_t sector = algorithm.sector_start(current);
            const uint32_t sector_length = algorithm.sector_size(current);
            if (sector_length == 0 || sector > current || sector_length > 0xFFFFFFFFu - sector) {
                set_failure(state, Phase::Erasing, Error::EraseFailed);
                return false;
            }
            const uint64_t sector_end = static_cast<uint64_t>(sector) + sector_length;
            if (sector_end <= current64 || sector_end <= static_cast<uint64_t>(address)) {
                set_failure(state, Phase::Erasing, Error::EraseFailed);
                return false;
            }

            if (!algorithm.erase_sector(sector)) {
                set_failure(state, Phase::Erasing, Error::EraseFailed);
                return false;
            }

            const uint64_t advance = sector_end > region_end ? region_end : sector_end;
            const uint64_t previous = address + done;
            if (advance <= previous) {
                set_failure(state, Phase::Erasing, Error::EraseFailed);
                return false;
            }
            const uint32_t previous_done = done;
            done = static_cast<uint32_t>(advance - address);
            if (done <= previous_done) {
                set_failure(state, Phase::Erasing, Error::EraseFailed);
                return false;
            }
            completed += done - previous_done;
            update_progress(state, started_at, 0, 20, completed, total);
        }
    }
    return true;
}

bool program_image(SwdHost &host, const FirmwareImage &source,
                   AlgorithmRunner &algorithm,
                   const std::atomic<bool> &cancel_requested, FlasherState &state,
                   std::chrono::steady_clock::time_point started_at,
                   uint8_t *page, size_t total)
{
    const uint32_t page_size = algorithm.page_size();
    state.phase = Phase::Programming;
    size_t completed = 0;
    for (size_t region = 0; region < source.region_count(); ++region) {
        const uint32_t address = source.region_address(region);
        const uint32_t size = source.region_size(region);

        for (uint32_t done = 0; done < size; done += page_size) {
            if (cancel_requested.load()) {
                set_failure(state, Phase::Cancelled, Error::Cancelled);
                return false;
            }

            const size_t chunk = std::min<size_t>(page_size, size - done);
            if (source.read(region, done, page, chunk) != chunk) {
                set_failure(state, Phase::Programming, Error::FileReadFailed);
                return false;
            }
            // The algorithm accepts full pages; pad the final partial page with
            // the device's erased-flash value (0xFF on most parts).
            if (chunk < page_size) {
                std::memset(page + chunk, static_cast<int>(algorithm.empty_value()),
                            page_size - chunk);
            }

            if (host.write_memory(algorithm.buffer(), page, page_size) !=
                HostStatus::Ok) {
                set_failure(state, Phase::Programming, Error::CommunicationError);
                return false;
            }
            if (!algorithm.program_page(address + done)) {
                ESP_LOGE(kTag, "ProgramPage failed at 0x%08X",
                         static_cast<unsigned>(address + done));
                set_failure(state, Phase::Programming, Error::ProgramFailed);
                return false;
            }

            completed += chunk;
            update_progress(state, started_at, 20, 90, completed, total);
        }
    }
    return true;
}

bool verify_image(SwdHost &host, const FirmwareImage &source,
                  AlgorithmRunner &algorithm,
                  const std::atomic<bool> &cancel_requested, FlasherState &state,
                  std::chrono::steady_clock::time_point started_at,
                  uint8_t *page, uint8_t *verify)
{
    const uint32_t page_size = algorithm.page_size();
    const bool algorithm_verify = algorithm.supports_verify();
    state.phase = Phase::Verifying;
    // Prefer the FLM's verify routine; it can account for device-specific
    // readback behavior such as ECC.
    ESP_LOGI(kTag, "verify: %s",
             algorithm_verify ? "flash algorithm Verify()" :
                                "read-back compare (FLM has no Verify)");

    for (size_t region = 0; region < source.region_count(); ++region) {
        const uint32_t address = source.region_address(region);
        const uint32_t size = source.region_size(region);

        for (uint32_t done = 0; done < size; done += page_size) {
            if (cancel_requested.load()) {
                set_failure(state, Phase::Cancelled, Error::Cancelled);
                return false;
            }

            const size_t chunk = std::min<size_t>(page_size, size - done);
            if (source.read(region, done, page, chunk) != chunk) {
                set_failure(state, Phase::Verifying, Error::FileReadFailed);
                return false;
            }

            if (algorithm_verify) {
                if (host.write_memory(algorithm.buffer(), page, chunk) !=
                    HostStatus::Ok) {
                    set_failure(state, Phase::Verifying, Error::CommunicationError);
                    return false;
                }
                if (!algorithm.verify_page(address + done,
                                           static_cast<uint32_t>(chunk))) {
                    set_failure(state, Phase::Verifying, Error::VerifyFailed);
                    return false;
                }
                continue;
            }

            if (host.read_memory(address + done, verify, chunk) !=
                HostStatus::Ok) {
                set_failure(state, Phase::Verifying, Error::CommunicationError);
                return false;
            }
            if (std::memcmp(page, verify, chunk) != 0) {
                set_failure(state, Phase::Verifying, Error::VerifyFailed);
                return false;
            }
        }
    }
    state.progress = 90;
    update_elapsed(state, started_at);
    return true;
}

} // namespace

Flasher::Flasher(SwdHost &host)
    : host_(host), flm_path_(nullptr), firmware_path_(nullptr)
{
}

bool Flasher::set_flm(const char *path)
{
    if (!flm_extension_supported(path)) return false;
    FILE *file = std::fopen(path, "rb");
    if (file == nullptr) return false;
    std::fclose(file);
    flm_path_ = path;
    return true;
}

bool Flasher::set_firmware(const char *path)
{
    if (!firmware_extension_supported(path)) return false;
    FILE *file = std::fopen(path, "rb");
    if (file == nullptr) return false;
    std::fclose(file);
    firmware_path_ = path;
    return true;
}

bool Flasher::cancel()
{
    if (state_.phase == Phase::Idle ||
        state_.phase == Phase::Completed ||
        state_.phase == Phase::Cancelled) {
        return false;
    }
    // Only the task running start() writes state_; the request is picked up
    // between pages/sectors and reported as Cancelled from there.
    cancel_requested_.store(true);
    return true;
}

FlasherState Flasher::state() const
{
    return state_;
}

bool Flasher::start()
{
    cancel_requested_.store(false);
    state_ = {};
    const auto started_at = std::chrono::steady_clock::now();
    auto finish = [&](bool succeeded) {
        if (succeeded) {
            state_.progress = 100;
            state_.phase = Phase::Completed;
            state_.error = Error::None;
        }
        update_elapsed(state_, started_at);
        return succeeded;
    };

    FlmImage flm;
    FirmwareImage source;
    if (!load_inputs(flm_path_, firmware_path_, state_, flm, source)) {
        return finish(false);
    }

    // Reject images outside the flash described by the FLM before touching
    // the target: erase_image would otherwise erase sectors the algorithm does
    // not own.
    for (size_t region = 0; region < source.region_count(); ++region) {
        const uint32_t address = source.region_address(region);
        const uint32_t size = source.region_size(region);
        if (!flm.covers(address, size)) {
            ESP_LOGE(kTag, "image region 0x%08X + %u is outside flash 0x%08X + %u",
                     static_cast<unsigned>(address), static_cast<unsigned>(size),
                     static_cast<unsigned>(flm.device_address()),
                     static_cast<unsigned>(flm.device_size()));
            set_failure(state_, Phase::Parsing, Error::FirmwareFormatInvalid);
            return finish(false);
        }
    }

    state_.phase = Phase::Connecting;
    host_.set_clock(clock_hz_);
    if (host_.connect() != HostStatus::Ok) {
        set_failure(state_, Phase::Connecting, Error::TargetNotConnected);
        return finish(false);
    }

    // Stop the core on the reset vector before uploading the algorithm. This
    // keeps a running application (and its watchdog) from interfering.
    const HostStatus reset_status = host_.reset_and_halt();
    if (reset_status != HostStatus::Ok) {
        ESP_LOGE(kTag, "target reset-and-halt failed (%d)",
                 static_cast<int>(reset_status));
        set_failure(state_, Phase::Connecting, Error::InitFailed);
        host_.disconnect();
        return finish(false);
    }

    AlgorithmRunner algorithm(host_, flm);
    bool initialized = false;
    bool cleanup_done = false;

    const bool succeeded = [&]() {
        if (!algorithm.prepare()) {
            set_failure(state_, Phase::Connecting, Error::InitFailed);
            return false;
        }
        if (!algorithm.init()) {
            set_failure(state_, Phase::Connecting, Error::InitFailed);
            return false;
        }
        initialized = true;

        const size_t total = source.total_size();
        ESP_LOGI(kTag, "image: %u region(s), %u B",
                 static_cast<unsigned>(source.region_count()),
                 static_cast<unsigned>(total));
        for (size_t region = 0;
             (region < source.region_count()) && (region < kImageRegionsLogged);
             ++region) {
            ESP_LOGI(kTag, "  region[%u]: 0x%08X + %u",
                     static_cast<unsigned>(region),
                     static_cast<unsigned>(source.region_address(region)),
                     static_cast<unsigned>(source.region_size(region)));
        }

        if (!erase_image(source, algorithm, cancel_requested_, state_,
                         started_at, total)) {
            return false;
        }

        const uint32_t page_size = algorithm.page_size();
        std::unique_ptr<uint8_t[]> page(new (std::nothrow) uint8_t[page_size]);
        if (!page) {
            set_failure(state_, Phase::Programming, Error::OutOfMemory);
            return false;
        }

        std::unique_ptr<uint8_t[]> verify;
        if (!algorithm.supports_verify()) {
            verify.reset(new (std::nothrow) uint8_t[page_size]);
            if (!verify) {
                set_failure(state_, Phase::Programming, Error::OutOfMemory);
                return false;
            }
        }

        if (!program_image(host_, source, algorithm, cancel_requested_, state_,
                           started_at, page.get(), total) ||
            !verify_image(host_, source, algorithm, cancel_requested_, state_,
                          started_at, page.get(), verify.get())) {
            return false;
        }

        state_.phase = Phase::Resetting;
        // Always try to leave the target in a usable state, even if UnInit fails.
        const bool uninit_ok = algorithm.uninit();
        initialized = false;
        const HostStatus reset_status = host_.reset(true);
        const HostStatus resume_status = host_.resume();
        cleanup_done = true;
        if (!uninit_ok) {
            set_failure(state_, Phase::Resetting, Error::UninitFailed);
            return false;
        }
        if ((reset_status != HostStatus::Ok) ||
            (resume_status != HostStatus::Ok)) {
            set_failure(state_, Phase::Resetting, Error::CommunicationError);
            return false;
        }
        return true;
    }();

    if (!succeeded && !cleanup_done) {
        // A failed or cancelled flash can leave the core halted with the
        // algorithm's registers and RAM contents in place. UnInit when the
        // algorithm was started, then reset and resume the target so it is not
        // left unusable until a power cycle.
        if (initialized) {
            algorithm.uninit();
        }
        host_.reset(true);
        host_.resume();
    }

    host_.disconnect();
    return finish(succeeded);
}

} // namespace rtslink
