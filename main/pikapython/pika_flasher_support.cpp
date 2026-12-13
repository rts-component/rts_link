// Script bindings for the offline flasher.
//
//   flash(flm, firmware)   program + verify, returns 0 on success
//   flminfo(path)          parse an FLM and print what was found
//   elfinfo(path)          parse an ELF (.elf/.axf, or an FLM) and print segments
//   targetinfo()           read IDCODE/CPUID/DHCSR without halting the target
//   memtest(addr, size)    round-trip a pattern through target RAM
//   clock(hz)              SWCLK frequency used by flash()
//
// What the user needs to see goes to the script console; the UART log keeps the
// step-by-step trace of the flash flow itself.
//
// The parsers stream from the file, so these commands also prove that a
// multi-hundred-KiB image can be inspected without holding it in RAM.

#include "pika_flasher_support.h"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "swdhost.h"
#include "elf.h"
#include "flasher.h"
#include "flm.h"

extern "C" {
#include "PikaObj.h"
#include "PikaPlatform.h"
}

namespace {

rtslink::SwdHost *g_host = nullptr;

// SWCLK used by flash(); bit-banged SWD at the link default is often too fast
// for a small target, so the value is adjustable from the console.
uint32_t g_clock_hz = 1000000;

// The platform signature takes char*, and the console already line-buffers, so
// one formatted write per line keeps the output readable.
void console(const char *format, ...)
{
    char line[192];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    pika_platform_printf((char *)"%s", line);
}

const char *phase_name(rtslink::Phase phase)
{
    switch (phase) {
    case rtslink::Phase::Idle: return "idle";
    case rtslink::Phase::LoadingFlm: return "loading-flm";
    case rtslink::Phase::LoadingFirmware: return "loading-firmware";
    case rtslink::Phase::Parsing: return "parsing";
    case rtslink::Phase::Connecting: return "connecting";
    case rtslink::Phase::Erasing: return "erasing";
    case rtslink::Phase::Programming: return "programming";
    case rtslink::Phase::Verifying: return "verifying";
    case rtslink::Phase::Resetting: return "resetting";
    case rtslink::Phase::Completed: return "completed";
    case rtslink::Phase::Cancelled: return "cancelled";
    }
    return "?";
}

const char *error_name(rtslink::Error error)
{
    switch (error) {
    case rtslink::Error::None: return "none";
    case rtslink::Error::FlmFileNotFound: return "flm-not-found";
    case rtslink::Error::FirmwareFileNotFound: return "firmware-not-found";
    case rtslink::Error::FileReadFailed: return "file-read-failed";
    case rtslink::Error::FlmFormatInvalid: return "flm-format-invalid";
    case rtslink::Error::FirmwareFormatInvalid: return "firmware-format-invalid";
    case rtslink::Error::FlmParseFailed: return "flm-parse-failed";
    case rtslink::Error::FirmwareParseFailed: return "firmware-parse-failed";
    case rtslink::Error::TargetNotConnected: return "target-not-connected";
    case rtslink::Error::InitFailed: return "init-failed";
    case rtslink::Error::ProbeError: return "probe-error";
    case rtslink::Error::CommunicationError: return "communication-error";
    case rtslink::Error::EraseFailed: return "erase-failed";
    case rtslink::Error::ProgramFailed: return "program-failed";
    case rtslink::Error::VerifyFailed: return "verify-failed";
    case rtslink::Error::OutOfMemory: return "out-of-memory";
    case rtslink::Error::Cancelled: return "cancelled";
    case rtslink::Error::UninitFailed: return "uninit-failed";
    }
    return "?";
}

// flash(flm, firmware): the Keil flash algorithm first, then the image
// (.hex / .elf / .axf).
void cmd_flash(PikaObj *self, Args *args)
{
    static char flm_arg[] = "flm";
    static char firmware_arg[] = "firmware";

    (void)self;
    char *flm = args_getStr(args, flm_arg);
    char *firmware = args_getStr(args, firmware_arg);

    if ((g_host == nullptr) || (flm == nullptr) || (firmware == nullptr)) {
        method_returnInt(args, -2);
        return;
    }

    rtslink::Flasher flasher(*g_host);
    flasher.set_clock(g_clock_hz);
    if (!flasher.set_flm(flm)) {
        console("flash: cannot use FLM (needs an existing .FLM file): %s\n", flm);
        method_returnInt(args, -3);
        return;
    }
    if (!flasher.set_firmware(firmware)) {
        console("flash: cannot use firmware (needs an existing .hex/.elf/.axf "
                "file): %s\n", firmware);
        method_returnInt(args, -4);
        return;
    }

    const bool ok = flasher.start();
    const rtslink::FlasherState state = flasher.state();
    console("flash %s: phase=%s error=%s progress=%u%% elapsed=%u ms\n",
            ok ? "ok" : "failed", phase_name(state.phase),
            error_name(state.error), state.progress, state.elapsed_ms);
    method_returnInt(args, ok ? 0 : -1);
}

void cmd_flminfo(PikaObj *self, Args *args)
{
    static char path_arg[] = "path";

    (void)self;
    char *path = args_getStr(args, path_arg);
    if (path == nullptr) {
        method_returnInt(args, -2);
        return;
    }

    rtslink::FlmImage flm;
    if (!flm.load(path)) {
        console("flminfo: not a usable FLM: %s\n", path);
        method_returnInt(args, -1);
        return;
    }

    const std::vector<uint8_t> &device = flm.flash_device();
    const char *name = (device.size() > 2) ?
        reinterpret_cast<const char *>(device.data() + 2) : "";
    console("flminfo: %s\n", path);
    console("  %-11s %.32s\n", "device", name);
    console("  %-11s %u B at 0x%08X\n", "blob",
            static_cast<unsigned>(flm.blob().size()), flm.blob_address());
    console("  %-11s %u B\n", "page", flm.page_size());
    console("  %-11s 0x%08X, %u B, %u sector(s)\n", "flash",
            flm.device_address(), flm.device_size(),
            static_cast<unsigned>(flm.sectors().size()));
    if (!flm.sectors().empty()) {
        console("  %-11s 0x%08X + %u\n", "sector[0]",
                flm.sectors()[0].address, flm.sectors()[0].size);
    }
    console("  %-11s 0x%08X\n", "Init", flm.init());
    console("  %-11s 0x%08X\n", "UnInit", flm.uninit());
    console("  %-11s 0x%08X\n", "EraseChip", flm.erase_chip());
    console("  %-11s 0x%08X\n", "EraseSector", flm.erase_sector());
    console("  %-11s 0x%08X\n", "ProgramPage", flm.program_page());
    if (flm.verify() != 0) {
        console("  %-11s 0x%08X (flash() calls the algorithm)\n", "Verify",
                flm.verify());
    } else {
        console("  %-11s none (flash() compares read-back)\n", "Verify");
    }
    console("  %-11s program %u ms, erase %u ms\n", "timeouts",
            flm.program_timeout_ms(), flm.erase_timeout_ms());
    method_returnInt(args, 0);
}

// Reads the identification registers without halting: proves that SWD and the
// AHB-AP work before blaming the flash algorithm.
void cmd_targetinfo(PikaObj *self, Args *args)
{
    (void)self;
    if (g_host == nullptr) {
        method_returnInt(args, -2);
        return;
    }

    g_host->set_clock(g_clock_hz);
    if (g_host->connect() != rtslink::HostStatus::Ok) {
        console("targetinfo: no answer on SWD\n");
        method_returnInt(args, -1);
        return;
    }

    uint32_t cpuid = 0;
    uint32_t dhcsr = 0;
    uint32_t ctrl_stat = 0;
    const rtslink::HostStatus cpuid_status = g_host->read_memory32(0xE000ED00u, cpuid);
    const rtslink::HostStatus dhcsr_status = g_host->read_memory32(0xE000EDF0u, dhcsr);
    g_host->read_dp(0x04, ctrl_stat);
    console("targetinfo:\n");
    console("  %-11s 0x%08X\n", "idcode",
            static_cast<unsigned>(g_host->idcode()));
    console("  %-11s 0x%08X\n", "cpuid", static_cast<unsigned>(cpuid));
    console("  %-11s 0x%08X\n", "dhcsr", static_cast<unsigned>(dhcsr));
    console("  %-11s 0x%08X\n", "ctrl_stat", static_cast<unsigned>(ctrl_stat));
    console("  %-11s cpuid=%d dhcsr=%d\n", "read status",
            static_cast<int>(cpuid_status), static_cast<int>(dhcsr_status));
    g_host->disconnect();
    method_returnInt(args, 0);
}

// Round-trips a pattern through target RAM: exercises the streaming memory
// access without involving flash at all.
void cmd_memtest(PikaObj *self, Args *args)
{
    static char addr_arg[] = "addr";
    static char size_arg[] = "size";

    (void)self;
    if (g_host == nullptr) {
        method_returnInt(args, -2);
        return;
    }

    const int address = args_getInt(args, addr_arg);
    int size = args_getInt(args, size_arg);
    if (address <= 0 || size <= 0 || size > 4096) {
        method_returnInt(args, -2);
        return;
    }
    size &= ~3;

    uint8_t *written = static_cast<uint8_t *>(malloc(static_cast<size_t>(size)));
    uint8_t *read_back = static_cast<uint8_t *>(malloc(static_cast<size_t>(size)));
    if ((written == nullptr) || (read_back == nullptr)) {
        free(written);
        free(read_back);
        method_returnInt(args, -3);
        return;
    }

    for (int i = 0; i < size; ++i) {
        written[i] = static_cast<uint8_t>((address + i) & 0xFF);
    }

    g_host->set_clock(g_clock_hz);
    if (g_host->connect() != rtslink::HostStatus::Ok) {
        console("memtest: no answer on SWD\n");
        free(written);
        free(read_back);
        method_returnInt(args, -4);
        return;
    }
    g_host->halt();
    g_host->clear_errors();

    int result = 0;
    const rtslink::HostStatus write_status = g_host->write_memory(
        static_cast<uint32_t>(address), written, static_cast<size_t>(size));
    if (write_status != rtslink::HostStatus::Ok) {
        console("memtest: write failed (%d)\n", static_cast<int>(write_status));
        result = -5;
    } else {
        const rtslink::HostStatus read_status = g_host->read_memory(
            static_cast<uint32_t>(address), read_back, static_cast<size_t>(size));
        if (read_status != rtslink::HostStatus::Ok) {
            console("memtest: read failed (%d)\n", static_cast<int>(read_status));
            result = -6;
        } else {
            int first_bad = -1;
            for (int i = 0; i < size; ++i) {
                if (written[i] != read_back[i]) {
                    first_bad = i;
                    break;
                }
            }
            if (first_bad >= 0) {
                console("memtest: 0x%08X[%d] wrote 0x%02X read 0x%02X\n",
                        static_cast<unsigned>(address) + static_cast<unsigned>(first_bad),
                        first_bad, written[first_bad], read_back[first_bad]);
                result = -7;
            } else {
                console("memtest: %d bytes at 0x%08X ok\n", size,
                        static_cast<unsigned>(address));
            }
        }
    }

    g_host->disconnect();
    free(written);
    free(read_back);
    method_returnInt(args, result);
}

// Sets the SWCLK frequency used by flash(); the probe default is often faster
// than a small target can follow.
void cmd_clock(PikaObj *self, Args *args)
{
    static char hz_arg[] = "hz";

    (void)self;
    const int hz = args_getInt(args, hz_arg);
    if (hz <= 0) {
        method_returnInt(args, -2);
        return;
    }

    g_clock_hz = static_cast<uint32_t>(hz);
    console("clock: SWCLK = %u Hz\n", g_clock_hz);
    method_returnInt(args, 0);
}

void cmd_elfinfo(PikaObj *self, Args *args)
{
    static char path_arg[] = "path";

    (void)self;
    char *path = args_getStr(args, path_arg);
    if (path == nullptr) {
        method_returnInt(args, -2);
        return;
    }

    rtslink::ElfImage elf;
    if (!elf.load(path)) {
        console("elfinfo: not a usable ELF: %s\n", path);
        method_returnInt(args, -1);
        return;
    }

    uint64_t total = 0;
    for (const rtslink::ElfSegment &segment : elf.segments()) total += segment.size;
    console("elfinfo: %s\n", path);
    console("  %-11s %u\n", "segments", static_cast<unsigned>(elf.segments().size()));
    console("  %-11s 0x%08X\n", "entry", elf.entry_address());
    console("  %-11s %u B (streamed)\n", "payload", static_cast<unsigned>(total));
    for (size_t i = 0; i < elf.segments().size(); ++i) {
        const rtslink::ElfSegment &segment = elf.segments()[i];
        char label[24];
        std::snprintf(label, sizeof(label), "segment[%u]", static_cast<unsigned>(i));
        console("  %-11s 0x%08X <- file+0x%06X, %u B\n", label,
                segment.address, segment.offset,
                static_cast<unsigned>(segment.size));
    }
    method_returnInt(args, 0);
}

} // namespace

extern "C" void pika_flasher_support_init(void *host)
{
    g_host = static_cast<rtslink::SwdHost *>(host);
}

extern "C" void pika_flasher_support_register_commands(void *root_ptr)
{
    PikaObj *root = static_cast<PikaObj *>(root_ptr);
    if (root == nullptr) {
        return;
    }

    static char flash_name[] = "flash";
    static char flash_args[] = "flm,firmware";
    class_defineMethod(root, flash_name, flash_args, cmd_flash);

    static char image_args[] = "path";

    static char flminfo_name[] = "flminfo";
    class_defineMethod(root, flminfo_name, image_args, cmd_flminfo);

    static char elfinfo_name[] = "elfinfo";
    class_defineMethod(root, elfinfo_name, image_args, cmd_elfinfo);

    static char targetinfo_name[] = "targetinfo";
    static char targetinfo_args[] = "";
    class_defineMethod(root, targetinfo_name, targetinfo_args, cmd_targetinfo);

    static char clock_name[] = "clock";
    static char clock_args[] = "hz";
    class_defineMethod(root, clock_name, clock_args, cmd_clock);

    static char memtest_name[] = "memtest";
    static char memtest_args[] = "addr,size";
    class_defineMethod(root, memtest_name, memtest_args, cmd_memtest);
}
