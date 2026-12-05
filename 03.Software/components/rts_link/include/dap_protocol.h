#pragma once

#include <cstdint>

// CMSIS-DAP command and response identifiers (CMSIS-DAP specification).
namespace rtslink {

// Command IDs
enum DapCommand : uint8_t {
    ID_DAP_Info = 0x00,
    ID_DAP_HostStatus = 0x01,
    ID_DAP_Connect = 0x02,
    ID_DAP_Disconnect = 0x03,
    ID_DAP_TransferConfigure = 0x04,
    ID_DAP_Transfer = 0x05,
    ID_DAP_TransferBlock = 0x06,
    ID_DAP_TransferAbort = 0x07,
    ID_DAP_WriteABORT = 0x08,
    ID_DAP_Delay = 0x09,
    ID_DAP_ResetTarget = 0x0A,
    ID_DAP_SWJ_Pins = 0x10,
    ID_DAP_SWJ_Clock = 0x11,
    ID_DAP_SWJ_Sequence = 0x12,
    ID_DAP_SWD_Configure = 0x13,
    ID_DAP_JTAG_Sequence = 0x14,
    ID_DAP_JTAG_Configure = 0x15,
    ID_DAP_JTAG_IDCODE = 0x16,
    ID_DAP_SWD_Sequence = 0x1D,
    ID_DAP_QueueCommands = 0x7E,
    ID_DAP_ExecuteCommands = 0x7F,
    ID_DAP_Invalid = 0xFF,
};

// Status
inline constexpr uint8_t DAP_OK = 0x00;
inline constexpr uint8_t DAP_ERROR = 0xFF;

// DAP_Info identifiers
inline constexpr uint8_t DAP_ID_VENDOR = 1;
inline constexpr uint8_t DAP_ID_PRODUCT = 2;
inline constexpr uint8_t DAP_ID_SER_NUM = 3;
inline constexpr uint8_t DAP_ID_CMSIS_DAP_VER = 4;
inline constexpr uint8_t DAP_ID_DEVICE_VENDOR = 5;
inline constexpr uint8_t DAP_ID_DEVICE_NAME = 6;
inline constexpr uint8_t DAP_ID_PRODUCT_FW_VER = 7;
inline constexpr uint8_t DAP_ID_CAPABILITIES = 0xF0;
inline constexpr uint8_t DAP_ID_TIMESTAMP_CLOCK = 0xF1;
inline constexpr uint8_t DAP_ID_SWO_BUFFER_SIZE = 0xFD;
inline constexpr uint8_t DAP_ID_PACKET_COUNT = 0xFE;
inline constexpr uint8_t DAP_ID_PACKET_SIZE = 0xFF;

// DAP_HostStatus type
inline constexpr uint8_t DAP_DEBUGGER_CONNECTED = 0;
inline constexpr uint8_t DAP_TARGET_RUNNING = 1;

// Debug ports
inline constexpr uint8_t DAP_PORT_DISABLED = 0;
inline constexpr uint8_t DAP_PORT_SWD = 1;
inline constexpr uint8_t DAP_PORT_JTAG = 2;
inline constexpr uint8_t DAP_PORT_AUTODETECT = 0;

// DAP_SWJ_Pins bit positions
inline constexpr uint8_t DAP_SWJ_SWCLK_TCK = 0;
inline constexpr uint8_t DAP_SWJ_SWDIO_TMS = 1;
inline constexpr uint8_t DAP_SWJ_TDI = 2;
inline constexpr uint8_t DAP_SWJ_TDO = 3;
inline constexpr uint8_t DAP_SWJ_nTRST = 5;
inline constexpr uint8_t DAP_SWJ_nRESET = 7;

// DAP_Transfer request bits
inline constexpr uint32_t DAP_TRANSFER_APnDP = 1u << 0;
inline constexpr uint32_t DAP_TRANSFER_RnW = 1u << 1;
inline constexpr uint32_t DAP_TRANSFER_A2 = 1u << 2;
inline constexpr uint32_t DAP_TRANSFER_A3 = 1u << 3;
inline constexpr uint32_t DAP_TRANSFER_MATCH_VALUE = 1u << 4;
inline constexpr uint32_t DAP_TRANSFER_MATCH_MASK = 1u << 5;
inline constexpr uint32_t DAP_TRANSFER_TIMESTAMP = 1u << 7;

// DAP_Transfer response values
inline constexpr uint8_t DAP_TRANSFER_OK = 1u << 0;
inline constexpr uint8_t DAP_TRANSFER_WAIT = 1u << 1;
inline constexpr uint8_t DAP_TRANSFER_FAULT = 1u << 2;
inline constexpr uint8_t DAP_TRANSFER_ERROR = 1u << 3;
inline constexpr uint8_t DAP_TRANSFER_MISMATCH = 1u << 4;

// SWD_Sequence info bits
inline constexpr uint32_t SWD_SEQUENCE_CLK = 0x3F;
inline constexpr uint32_t SWD_SEQUENCE_DIN = 0x80;

// Debug Port register addresses
inline constexpr uint32_t DP_IDCODE = 0x00;
inline constexpr uint32_t DP_ABORT = 0x00;
inline constexpr uint32_t DP_CTRL_STAT = 0x04;
inline constexpr uint32_t DP_SELECT = 0x08;
inline constexpr uint32_t DP_RDBUFF = 0x0C;

} // namespace rtslink
