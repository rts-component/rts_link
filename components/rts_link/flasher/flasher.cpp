#include "flasher.h"

#include "swdhost.h"
#include "elf.h"
#include "flm.h"
#include "hex.h"

#include <esp_log.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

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

class FirmwareSource {
public:
    virtual ~FirmwareSource() = default;

    virtual size_t region_count() const = 0;
    virtual uint32_t region_address(size_t index) const = 0;
    virtual uint32_t region_size(size_t index) const = 0;

    // Reads up to `length` bytes of region `index`. Returns bytes read.
    virtual size_t read(size_t index, uint32_t offset, uint8_t *buffer,
                        size_t length) const = 0;

    size_t total_size() const
    {
        size_t total = 0;
        for (size_t i = 0; i < region_count(); ++i) total += region_size(i);
        return total;
    }
};

// Intel HEX has already been decoded into segments; the text file is gone.
class HexSource : public FirmwareSource {
public:
    bool load(const char *path) { return parse_hex(path, segments_); }

    size_t region_count() const override { return segments_.size(); }
    uint32_t region_address(size_t index) const override
    {
        return segments_[index].address;
    }
    uint32_t region_size(size_t index) const override
    {
        return static_cast<uint32_t>(segments_[index].data.size());
    }
    size_t read(size_t index, uint32_t offset, uint8_t *buffer,
                size_t length) const override
    {
        const std::vector<uint8_t> &data = segments_[index].data;
        if (offset >= data.size()) return 0;
        const size_t available = data.size() - offset;
        const size_t wanted = (length < available) ? length : available;
        std::memcpy(buffer, data.data() + offset, wanted);
        return wanted;
    }

private:
    std::vector<HexSegment> segments_;
};

// ELF (and its .axf spelling): the file stays open, only the segment table is
// in RAM.
class ElfSource : public FirmwareSource {
public:
    bool load(const char *path) { return image_.load(path); }

    size_t region_count() const override { return image_.segments().size(); }
    uint32_t region_address(size_t index) const override
    {
        return image_.segments()[index].address;
    }
    uint32_t region_size(size_t index) const override
    {
        return image_.segments()[index].size;
    }
    size_t read(size_t index, uint32_t offset, uint8_t *buffer,
                size_t length) const override
    {
        return image_.read_segment(index, offset, buffer, length);
    }

private:
    ElfImage image_;
};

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
    return has_extension(path, ".HEX", ".hex") ||
           has_extension(path, ".ELF", ".elf") ||
           has_extension(path, ".AXF", ".axf");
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
    const auto start_time = std::chrono::steady_clock::now();
    auto finish = [&](Phase phase, Error error) {
        state_.phase = phase;
        state_.error = error;
        state_.elapsed_ms = elapsed_ms(
            start_time, std::chrono::steady_clock::now());
    };

    if (flm_path_ == nullptr) {
        finish(Phase::LoadingFlm, Error::FlmFileNotFound);
        return false;
    }

    state_.phase = Phase::LoadingFlm;
    FILE *flm = std::fopen(flm_path_, "rb");
    if (flm == nullptr) {
        finish(Phase::LoadingFlm, Error::FlmFileNotFound);
        return false;
    }
    std::fclose(flm);
    FlmImage flm_image;
    if (!flm_image.load(flm_path_)) {
        finish(Phase::Parsing, Error::FlmParseFailed);
        return false;
    }

    if (firmware_path_ == nullptr) {
        finish(Phase::LoadingFirmware, Error::FirmwareFileNotFound);
        return false;
    }

    state_.phase = Phase::LoadingFirmware;
    FILE *firmware = std::fopen(firmware_path_, "rb");
    if (firmware == nullptr) {
        finish(Phase::LoadingFirmware, Error::FirmwareFileNotFound);
        return false;
    }
    std::fclose(firmware);

    state_.phase = Phase::Parsing;
    const size_t firmware_length = std::strlen(firmware_path_);
    const bool is_hex =
        firmware_length >= 4 &&
        (std::strcmp(firmware_path_ + firmware_length - 4, ".hex") == 0 ||
         std::strcmp(firmware_path_ + firmware_length - 4, ".HEX") == 0);

    std::unique_ptr<FirmwareSource> source;
    if (is_hex) {
        auto hex = std::make_unique<HexSource>();
        if (!hex->load(firmware_path_)) {
            finish(Phase::Parsing, Error::FirmwareParseFailed);
            return false;
        }
        source = std::move(hex);
    } else {
        auto elf = std::make_unique<ElfSource>();
        if (!elf->load(firmware_path_)) {
            finish(Phase::Parsing, Error::FirmwareParseFailed);
            return false;
        }
        source = std::move(elf);
    }

    state_.phase = Phase::Connecting;
    host_.set_clock(clock_hz_);
    const HostStatus connect_status = host_.connect();
    if (connect_status != HostStatus::Ok) {
        finish(Phase::Connecting, Error::TargetNotConnected);
        return false;
    }

    AlgorithmRunner algorithm(host_, flm_image);
    if (!algorithm.prepare() || !algorithm.init()) {
        host_.disconnect();
        finish(Phase::Connecting, Error::InitFailed);
        return false;
    }

    // Parsed image summary: what is about to be erased and programmed. Worth a
    // line per region, because it is the only place the file's real extent shows
    // up (a .hex can carry any number of disjoint blocks).
    const size_t total = source->total_size();
    ESP_LOGI(kTag, "image: %u region(s), %u B",
             static_cast<unsigned>(source->region_count()),
             static_cast<unsigned>(total));
    for (size_t region = 0;
         (region < source->region_count()) && (region < kImageRegionsLogged);
         ++region) {
        ESP_LOGI(kTag, "  region[%u]: 0x%08X + %u", static_cast<unsigned>(region),
                 static_cast<unsigned>(source->region_address(region)),
                 static_cast<unsigned>(source->region_size(region)));
    }

    size_t completed = 0;
    auto update_progress = [&](uint32_t from, uint32_t to) {
        state_.progress = (total == 0) ? to :
            static_cast<uint8_t>(from + (completed * (to - from)) / total);
        state_.elapsed_ms = elapsed_ms(
            start_time, std::chrono::steady_clock::now());
    };

    // Erase every sector the image touches. Walking the descriptor's sector
    // table keeps non-uniform devices correct.
    state_.phase = Phase::Erasing;
    for (size_t region = 0; region < source->region_count(); ++region) {
        const uint32_t address = source->region_address(region);
        const uint32_t size = source->region_size(region);

        for (uint32_t done = 0; done < size; ) {
            if (cancel_requested_.load()) {
                host_.disconnect();
                finish(Phase::Cancelled, Error::Cancelled);
                return false;
            }

            const uint32_t current = address + done;
            const uint32_t sector = algorithm.sector_start(current);
            const uint32_t sector_length = algorithm.sector_size(current);
            if (!algorithm.erase_sector(sector)) {
                host_.disconnect();
                finish(Phase::Erasing, Error::EraseFailed);
                return false;
            }
            done = (sector + sector_length) - address;
            if (done > size) done = size;
            completed = 0; // erase is reported separately from programming
            update_progress(0, 20);
        }
    }

    const uint32_t page_size = algorithm.page_size();
    std::unique_ptr<uint8_t[]> page(new (std::nothrow) uint8_t[page_size]);
    if (!page) {
        host_.disconnect();
        finish(Phase::Programming, Error::OutOfMemory);
        return false;
    }

    // Verify with the algorithm when the FLM exports Verify(): it knows the
    // device's own readback rules (ECC, blank/erase quirks), so it is the
    // authoritative check. Only fall back to comparing bytes read over the debug
    // port when the FLM has no Verify.
    const bool algorithm_verify = algorithm.supports_verify();
    // The read-back fallback needs a second page; the algorithm path reuses the
    // staging buffer it already uploaded.
    std::unique_ptr<uint8_t[]> verify;
    if (!algorithm_verify) {
        verify.reset(new (std::nothrow) uint8_t[page_size]);
        if (!verify) {
            host_.disconnect();
            finish(Phase::Programming, Error::OutOfMemory);
            return false;
        }
    }

    state_.phase = Phase::Programming;
    completed = 0;
    for (size_t region = 0; region < source->region_count(); ++region) {
        const uint32_t address = source->region_address(region);
        const uint32_t size = source->region_size(region);

        for (uint32_t done = 0; done < size; done += page_size) {
            if (cancel_requested_.load()) {
                host_.disconnect();
                finish(Phase::Cancelled, Error::Cancelled);
                return false;
            }

            const size_t chunk = std::min<size_t>(page_size, size - done);
            if (source->read(region, done, page.get(), chunk) != chunk) {
                host_.disconnect();
                finish(Phase::Programming, Error::FileReadFailed);
                return false;
            }
            // The algorithm always programs a full page; the tail of the last
            // one lies in the sector that was erased above.
            if (chunk < page_size) {
                std::memset(page.get() + chunk, 0xFF, page_size - chunk);
            }

            if (host_.write_memory(algorithm.buffer(), page.get(), page_size) !=
                HostStatus::Ok) {
                host_.disconnect();
                finish(Phase::Programming, Error::CommunicationError);
                return false;
            }
            if (!algorithm.program_page(address + done)) {
                host_.disconnect();
                finish(Phase::Programming, Error::ProgramFailed);
                return false;
            }

            completed += chunk;
            update_progress(20, 90);
        }
    }

    // Verify with the algorithm when the FLM exports Verify(): it knows the
    // device's own readback rules (ECC, blank/erase quirks), so it is the
    // authoritative check. Only fall back to comparing bytes read over the debug
    // port when the FLM has no Verify.
    state_.phase = Phase::Verifying;
    ESP_LOGI(kTag, "verify: %s",
             algorithm_verify ? "flash algorithm Verify()" :
                                "read-back compare (FLM has no Verify)");
    for (size_t region = 0; region < source->region_count(); ++region) {
        const uint32_t address = source->region_address(region);
        const uint32_t size = source->region_size(region);

        for (uint32_t done = 0; done < size; done += page_size) {
            if (cancel_requested_.load()) {
                host_.disconnect();
                finish(Phase::Cancelled, Error::Cancelled);
                return false;
            }

            const size_t chunk = std::min<size_t>(page_size, size - done);
            if (source->read(region, done, page.get(), chunk) != chunk) {
                host_.disconnect();
                finish(Phase::Verifying, Error::FileReadFailed);
                return false;
            }

            if (algorithm_verify) {
                if (host_.write_memory(algorithm.buffer(), page.get(), chunk) !=
                    HostStatus::Ok) {
                    host_.disconnect();
                    finish(Phase::Verifying, Error::CommunicationError);
                    return false;
                }
                if (!algorithm.verify_page(address + done,
                                           static_cast<uint32_t>(chunk))) {
                    host_.disconnect();
                    finish(Phase::Verifying, Error::VerifyFailed);
                    return false;
                }
                continue;
            }

            if (host_.read_memory(address + done, verify.get(), chunk) !=
                HostStatus::Ok) {
                host_.disconnect();
                finish(Phase::Verifying, Error::CommunicationError);
                return false;
            }
            if (std::memcmp(page.get(), verify.get(), chunk) != 0) {
                host_.disconnect();
                finish(Phase::Verifying, Error::VerifyFailed);
                return false;
            }
        }
    }

    state_.progress = 100;

    // fnc = 3 tells the algorithm we are done; then let the target run.
    state_.phase = Phase::Resetting;
    algorithm.uninit();
    host_.reset(true);
    host_.resume();
    host_.disconnect();

    state_.progress = 100;
    state_.phase = Phase::Completed;
    state_.error = Error::None;
    state_.elapsed_ms = elapsed_ms(
        start_time, std::chrono::steady_clock::now());
    return true;
}

} // namespace rtslink
