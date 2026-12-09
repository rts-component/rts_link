#pragma once

// Cortex-M debug interface and CoreSight MEM-AP register map.
//
// The numeric values are defined by the ARM architecture (ARMv6-M / ARMv7-M
// debug chapter) and by the CoreSight ADIv5 component architecture; this header
// is a hand-written subset in the style used by this component, not a copy of
// any vendor header. Only the registers and fields the DAP engine and the flash
// algorithm runner touch are declared here.
//
// Naming: k<Register><Field>, so kDhcsrHalt is the C_HALT bit of DHCSR.

#include <cstdint>

namespace rtslink {
namespace cm {

// ---------------------------------------------------------------------------
// Debug Port (DP) ABORT and CTRL/STAT bits. The register addresses themselves
// belong to the CMSIS-DAP protocol layer and live in dap_protocol.h.
// ---------------------------------------------------------------------------

// ABORT: write-one-to-clear bits for the sticky error flags.
constexpr uint32_t kAbortStickyCompareClear = 1u << 1;
constexpr uint32_t kAbortStickyErrorClear = 1u << 2;
constexpr uint32_t kAbortWriteDataErrorClear = 1u << 3;
constexpr uint32_t kAbortStickyOverrunClear = 1u << 4;
constexpr uint32_t kAbortClearAll =
    kAbortStickyCompareClear | kAbortStickyErrorClear |
    kAbortWriteDataErrorClear | kAbortStickyOverrunClear;

// CTRL/STAT: power domain requests and the flags an access can raise.
constexpr uint32_t kCtrlStatStickyError = 1u << 5;
constexpr uint32_t kCtrlStatWriteDataError = 1u << 7;
constexpr uint32_t kCtrlStatDebugPowerUpRequest = 1u << 28;
constexpr uint32_t kCtrlStatDebugPowerUpAck = 1u << 29;
constexpr uint32_t kCtrlStatSystemPowerUpRequest = 1u << 30;
constexpr uint32_t kCtrlStatSystemPowerUpAck = 1u << 31;
constexpr uint32_t kCtrlStatPowerUpRequest =
    kCtrlStatDebugPowerUpRequest | kCtrlStatSystemPowerUpRequest;
constexpr uint32_t kCtrlStatPowerUpAck =
    kCtrlStatDebugPowerUpAck | kCtrlStatSystemPowerUpAck;

// SELECT: which access port and which register bank an AP transfer hits.
constexpr uint32_t kSelectApselShift = 24;
constexpr uint32_t kSelectApBankMask = 0xF0; // mirrors address bits [7:4]

// ---------------------------------------------------------------------------
// Access Port (MEM-AP) registers. The low nibble is the A[3:2] transfer
// address; bits [7:4] select the bank.
// ---------------------------------------------------------------------------
constexpr uint8_t kApCsw = 0x00;
constexpr uint8_t kApTar = 0x04;
constexpr uint8_t kApDrw = 0x0C;
constexpr uint8_t kApRom = 0xF8;
constexpr uint8_t kApIdr = 0xFC;

// CSW: transfer size, address increment behaviour and master attributes.
constexpr uint32_t kCswSizeMask = 0x7u;
constexpr uint32_t kCswSize8 = 0x0u;
constexpr uint32_t kCswSize16 = 0x1u;
constexpr uint32_t kCswSize32 = 0x2u;
constexpr uint32_t kCswAddressIncrementSingle = 1u << 4;
constexpr uint32_t kCswAddressIncrementPacked = 1u << 5;
constexpr uint32_t kCswDeviceEnabled = 1u << 6;
constexpr uint32_t kCswTransferInProgress = 1u << 7;
constexpr uint32_t kCswReserved = 1u << 24;       // read-as-one bit
constexpr uint32_t kCswHprotPrivileged = 1u << 25;
constexpr uint32_t kCswMasterDebug = 1u << 29;

// What the flasher uses everywhere: 32-bit accesses, single auto increment,
// debug master, privileged data.
constexpr uint32_t kCswWordAccess = kCswSize32 | kCswAddressIncrementSingle |
                                    kCswDeviceEnabled | kCswReserved |
                                    kCswHprotPrivileged | kCswMasterDebug;

// ---------------------------------------------------------------------------
// Core debug registers in the System Control Space.
// ---------------------------------------------------------------------------
constexpr uint32_t kCpuidAddress = 0xE000ED00;
constexpr uint32_t kAircrAddress = 0xE000ED0C;
constexpr uint32_t kDfsrAddress = 0xE000ED30;
constexpr uint32_t kDhcsrAddress = 0xE000EDF0;
constexpr uint32_t kDcrsrAddress = 0xE000EDF4;
constexpr uint32_t kDcrdrAddress = 0xE000EDF8;
constexpr uint32_t kDemcrAddress = 0xE000EDFC;

// AIRCR: writes need the key in bits [31:16].
constexpr uint32_t kAircrKey = 0x05FA0000u;
constexpr uint32_t kAircrSystemResetRequest = 1u << 2;
constexpr uint32_t kAircrSystemReset = kAircrKey | kAircrSystemResetRequest;

// DEMCR: vector catch and monitor control.
constexpr uint32_t kDemcrVcCoreReset = 1u << 0;
constexpr uint32_t kDemcrVcHardFault = 1u << 10;

// DHCSR: writes need the key in bits [31:16]; bits [15:0] control, [31:16] status.
constexpr uint32_t kDhcsrKey = 0xA05Fu << 16;
constexpr uint32_t kDhcsrEnable = 1u << 0;
constexpr uint32_t kDhcsrHalt = 1u << 1;
constexpr uint32_t kDhcsrStep = 1u << 2;
constexpr uint32_t kDhcsrMaskInterrupts = 1u << 3;
constexpr uint32_t kDhcsrRegisterReady = 1u << 16;
constexpr uint32_t kDhcsrHalted = 1u << 17;
constexpr uint32_t kDhcsrSleeping = 1u << 18;
constexpr uint32_t kDhcsrLockup = 1u << 19;

constexpr uint32_t kDhcsrHaltRequest =
    kDhcsrKey | kDhcsrEnable | kDhcsrHalt;
constexpr uint32_t kDhcsrHaltRequestMasked =
    kDhcsrKey | kDhcsrEnable | kDhcsrMaskInterrupts | kDhcsrHalt;
constexpr uint32_t kDhcsrRunRequest = kDhcsrKey | kDhcsrEnable;
constexpr uint32_t kDhcsrRunRequestMasked =
    kDhcsrKey | kDhcsrEnable | kDhcsrMaskInterrupts;

// DCRSR: bits [6:0] pick the register, bit 16 selects write.
constexpr uint32_t kDcrsrRegisterMask = 0x7Fu;
constexpr uint32_t kDcrsrWrite = 1u << 16;

// xPSR value used before entering an algorithm: Thumb bit set, no flags.
constexpr uint32_t kXpsrThumb = 1u << 24;

} // namespace cm
} // namespace rtslink
