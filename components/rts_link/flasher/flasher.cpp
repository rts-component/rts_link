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

// The descriptor's own timeouts are a hint; keep a floor so a slow part does not
// look like a hung algorithm.
constexpr uint32_t kAlgoInitTimeoutMs = 5000;
constexpr uint32_t kAlgoEraseTimeoutMs = 20000;
constexpr uint32_t kAlgoProgramTimeoutMs = 5000;
// Verify reads the flash back through the controller, so it is not slower than
// programming the same page.
constexpr uint32_t kAlgoVerifyTimeoutMs = 5000;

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
    buffer_ = align_up(static_base_, 4);
    stack_top_ = align_up(buffer_ + page_size_ + kAlgoStackSize, 8);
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
    const bool uploaded =
        host_.read_memory(flm_.blob_address(), echo.get(), blob.size()) ==
            HostStatus::Ok &&
        std::memcmp(echo.get(), blob.data(), blob.size()) == 0;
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

    const bool registers_ok =
        host_.write_core_register(CoreReg::R0, arg0) == HostStatus::Ok &&
        host_.write_core_register(CoreReg::R1, arg1) == HostStatus::Ok &&
        host_.write_core_register(CoreReg::R2, arg2) == HostStatus::Ok &&
        host_.write_core_register(CoreReg::R3, 0) == HostStatus::Ok &&
        host_.write_core_register(CoreReg::R9, static_base_) == HostStatus::Ok &&
        host_.write_core_register(CoreReg::Sp, stack_top_) == HostStatus::Ok &&
        host_.write_core_register(CoreReg::Lr, breakpoint_ | 1u) == HostStatus::Ok &&
        host_.write_core_register(CoreReg::Pc, entry | 1u) == HostStatus::Ok &&
        // Thumb state; the algorithm is always Thumb code.
        host_.write_core_register(CoreReg::Xpsr, 0x01000000u) == HostStatus::Ok;
    if (!registers_ok) {
        return false;
    }

    if (host_.halt_masked() != HostStatus::Ok ||
        host_.resume_masked() != HostStatus::Ok) {
        return false;
    }

    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    bool halted = false;
    while (std::chrono::steady_clock::now() < deadline) {
        if (host_.is_halted(halted) != HostStatus::Ok) {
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
        ESP_LOGE(kTag, "flash algorithm at 0x%08X did not reach the breakpoint",
                 static_cast<unsigned>(pc));
        return false;
    }

    return host_.read_core_register(CoreReg::R0, result) == HostStatus::Ok;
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
    return check("EraseSector", flm_.erase_sector(), address, 0, 0,
                 kAlgoEraseTimeoutMs);
}

bool AlgorithmRunner::program_page(uint32_t address)
{
    // ProgramPage(adr, sz, buf) — buf already holds the staged page.
    return check("ProgramPage", flm_.program_page(), address, page_size_, buffer_,
                 kAlgoProgramTimeoutMs);
}

bool AlgorithmRunner::verify_page(uint32_t address, uint32_t size)
{
    // Verify(adr, sz, buf) — same argument layout as ProgramPage, buf already
    // holds the expected contents.
    return check("Verify", flm_.verify(), address, size, buffer_,
                 kAlgoVerifyTimeoutMs);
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
    for (size_t region = 0; region < source.region_count(); ++region) {
        const uint32_t address = source.region_address(region);
        const uint32_t size = source.region_size(region);

        for (uint32_t done = 0; done < size; ) {
            if (cancel_requested.load()) {
                set_failure(state, Phase::Cancelled, Error::Cancelled);
                return false;
            }

            const uint32_t current = address + done;
            const uint32_t sector = algorithm.sector_start(current);
            const uint32_t sector_length = algorithm.sector_size(current);
            if (!algorithm.erase_sector(sector)) {
                set_failure(state, Phase::Erasing, Error::EraseFailed);
                return false;
            }
            done = (sector + sector_length) - address;
            if (done > size) done = size;
            update_progress(state, started_at, 0, 20, 0, total);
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
            // erased-flash bytes.
            if (chunk < page_size) {
                std::memset(page + chunk, 0xFF, page_size - chunk);
            }

            if (host.write_memory(algorithm.buffer(), page, page_size) !=
                HostStatus::Ok) {
                set_failure(state, Phase::Programming, Error::CommunicationError);
                return false;
            }
            if (!algorithm.program_page(address + done)) {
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
    cancel_requested_.store(true);
    state_.phase = Phase::Cancelled;
    state_.error = Error::Cancelled;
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

    state_.phase = Phase::Connecting;
    host_.set_clock(clock_hz_);
    if (host_.connect() != HostStatus::Ok) {
        set_failure(state_, Phase::Connecting, Error::TargetNotConnected);
        return finish(false);
    }

    AlgorithmRunner algorithm(host_, flm);
    const bool succeeded = [&]() {
        if (!algorithm.prepare() || !algorithm.init()) {
            set_failure(state_, Phase::Connecting, Error::InitFailed);
            return false;
        }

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
        const HostStatus reset_status = host_.reset(true);
        const HostStatus resume_status = host_.resume();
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

    host_.disconnect();
    return finish(succeeded);
}

} // namespace rtslink
