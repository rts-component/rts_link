#pragma once

#include <cstddef>
#include <cstdint>
#include <atomic>

namespace rtslink {

class SwdHost;

enum class Error : uint8_t {
        None,
        FlmFileNotFound,
        FirmwareFileNotFound,
        FileReadFailed,
        FlmFormatInvalid,
        FirmwareFormatInvalid,
        FlmParseFailed,
        FirmwareParseFailed,
        TargetNotConnected,
        InitFailed,
        ProbeError,
        CommunicationError,
        EraseFailed,
        ProgramFailed,
        VerifyFailed,
        OutOfMemory,
        Cancelled,
        UninitFailed,
    };

    enum class Phase : uint8_t {
        Idle,
        LoadingFlm,
        LoadingFirmware,
        Parsing,
        Connecting,
        Erasing,
        Programming,
        Verifying,
        Resetting,
        Completed,
        Cancelled,
    };

struct FlasherState {
    Phase phase = Phase::Idle;
    Error error = Error::None;
    uint8_t progress = 0;
    uint32_t elapsed_ms = 0;
};

class Flasher {
public:
    explicit Flasher(SwdHost &host);

    bool set_flm(const char *path);
    bool set_firmware(const char *path);

    // SWCLK used while flashing. Bit-banged SWD at the host's default speed is
    // often too fast for a small target MCU, so the flasher starts from a
    // conservative value.
    void set_clock(uint32_t hz) { clock_hz_ = hz; }
    uint32_t clock() const { return clock_hz_; }

    bool start();
    bool cancel();

    FlasherState state() const;

private:
    SwdHost &host_;
    const char* flm_path_;
    const char* firmware_path_;
    uint32_t clock_hz_ = 1000000;
    std::atomic<bool> cancel_requested_{false};
    mutable FlasherState state_;
};

}