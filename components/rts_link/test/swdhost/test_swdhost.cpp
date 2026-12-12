// Unit tests for rtslink::SwdHost, driven against FakeSwdTarget.
//
// Unity is used so exactly these cases run in both places:
//   * on the PC: components/rts_link/test/swdhost CMake project;
//   * on the board: hosttest() from the script console.
//
// Nothing here touches real pins; the hardware checks live in the application.

#include <cstdint>
#include <cstring>
#include <vector>

#include "unity.h"

#include "dap.h"
#include "dap_protocol.h"
#include "debug_cm.h"
#include "test_fake_swd_target.h"
#include "swdhost.h"
#include "test_swdhost_support.h"

namespace {

using rtslink::CoreReg;
using rtslink::HostStatus;
using rtslink::SwdConfig;

constexpr uint32_t kRamBase = 0x20000000u;

uint32_t le32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// A target that is already connected, which most tests want.
struct Fixture {
    rsttest::FakeSwdTarget target;
    rtslink::SwdHost host{target};

    Fixture()
    {
        host.set_clock(1000000);
        TEST_ASSERT_HOST_STATUS(HostStatus::Ok, host.connect());
    }
};

// --- session --------------------------------------------------------------

void test_connect_reports_idcode()
{
    rsttest::FakeSwdTarget target;
    rtslink::SwdHost host(target);

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, host.connect());
    TEST_ASSERT_TRUE(host.connected());
    TEST_ASSERT_EQUAL_HEX32(rsttest::FakeSwdTarget::kDefaultIdcode, host.idcode());
    TEST_ASSERT_EQUAL_UINT32(1, target.init_calls());
}

void test_connect_starts_the_line_properly()
{
    rsttest::FakeSwdTarget target;
    rtslink::SwdHost host(target);
    host.connect();

    // Two line resets (before and after the switch) plus the JTAG-to-SWD code.
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(112, target.line_reset_bits());
    TEST_ASSERT_TRUE(target.switch_was_jtag_to_swd());
}

void test_probe_swd_input_sequence_packs_partial_byte_lsb_first()
{
    rsttest::FakeSwdTarget target;
    const std::vector<uint8_t> input_bits = {1, 0, 1, 1, 0, 0, 1, 0, 1};
    uint8_t output[2] = {};
    target.set_read_bits(input_bits);

    target.swd_sequence(rtslink::SWD_SEQUENCE_DIN | 9u, nullptr, output);

    TEST_ASSERT_EQUAL_HEX8(0x4Du, output[0]);
    TEST_ASSERT_EQUAL_HEX8(0x01u, output[1]);
}

void test_probe_set_pins_uses_select_mask()
{
    rsttest::FakeSwdTarget target;
    target.swdio_set_output(false);
    target.set_pins(0, (1u << rtslink::DAP_SWJ_SWCLK_TCK) |
                           (1u << rtslink::DAP_SWJ_nRESET));

    TEST_ASSERT_FALSE(target.swclk_level());
    TEST_ASSERT_FALSE(target.nreset_level());
    TEST_ASSERT_FALSE(target.swdio_output());

    target.set_pins(1u << rtslink::DAP_SWJ_SWDIO_TMS,
                    1u << rtslink::DAP_SWJ_SWDIO_TMS);
    TEST_ASSERT_TRUE(target.swdio_output());
    TEST_ASSERT_TRUE(target.swdio_level());
    TEST_ASSERT_FALSE(target.swclk_level());
    TEST_ASSERT_FALSE(target.nreset_level());
}

void test_connect_without_target()
{
    rsttest::FakeSwdTarget target;
    rtslink::SwdHost host(target);
    target.set_silent(true);

    TEST_ASSERT_HOST_STATUS(HostStatus::NoTarget, host.connect());
    TEST_ASSERT_FALSE(host.connected());
}

void test_connect_rejects_useless_idcode()
{
    rsttest::FakeSwdTarget target;
    rtslink::SwdHost host(target);
    target.set_idcode(0xFFFFFFFFu);

    TEST_ASSERT_HOST_STATUS(HostStatus::NoTarget, host.connect());
}

void test_connect_fails_when_probe_refuses()
{
    rsttest::FakeSwdTarget target;
    rtslink::SwdHost host(target);
    target.set_init_succeeds(false);

    TEST_ASSERT_HOST_STATUS(HostStatus::NotInitialized, host.connect());
    target.set_init_succeeds(true);
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, host.connect());
}

void test_connect_clears_sticky_error()
{
    rsttest::FakeSwdTarget target;
    rtslink::SwdHost host(target);
    target.set_sticky_error(true);

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, host.connect());
    TEST_ASSERT_FALSE(target.sticky_error());
}

void test_connect_without_power_ack_still_works()
{
    // Some Cortex-M0+ parts do not implement the CTRL/STAT acknowledges.
    rsttest::FakeSwdTarget target;
    rtslink::SwdHost host(target);
    target.set_power_ack(false);

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, host.connect());
}

void test_disconnect_releases_the_probe()
{
    rsttest::FakeSwdTarget target;
    rtslink::SwdHost host(target);
    host.connect();
    host.disconnect();

    TEST_ASSERT_FALSE(host.connected());
    TEST_ASSERT_EQUAL_UINT32(1, target.deinit_calls());
}

void test_clock_and_config_reach_the_probe()
{
    rsttest::FakeSwdTarget target;
    rtslink::SwdHost host(target);

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, host.set_clock(500000));
    TEST_ASSERT_EQUAL_UINT32(0, target.clock_hz());
    TEST_ASSERT_HOST_STATUS(HostStatus::InvalidArgument, host.set_clock(0));

    SwdConfig config;
    config.turnaround_cycles = 2;
    config.idle_cycles = 4;
    config.always_data_phase = true;
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, host.set_swd_config(config));
    TEST_ASSERT_EQUAL_UINT8(1, target.swd_config().turnaround_cycles);

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, host.connect());
    TEST_ASSERT_EQUAL_UINT32(500000, target.clock_hz());
    TEST_ASSERT_EQUAL_UINT8(2, target.swd_config().turnaround_cycles);
    TEST_ASSERT_EQUAL_UINT8(4, target.swd_config().idle_cycles);
    TEST_ASSERT_TRUE(target.swd_config().always_data_phase);
}

void test_probe_lease_excludes_other_host()
{
    rsttest::FakeSwdTarget target;
    rtslink::SwdHost first(target);
    rtslink::SwdHost second(target);

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, first.connect());
    TEST_ASSERT_HOST_STATUS(HostStatus::Busy, second.connect());
    TEST_ASSERT_EQUAL_UINT32(1, target.init_calls());
    TEST_ASSERT_EQUAL_UINT32(0, target.deinit_calls());

    second.disconnect();
    TEST_ASSERT_EQUAL_UINT32(0, target.deinit_calls());
    uint32_t idcode = 0;
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, first.read_dp(rtslink::DP_IDCODE, idcode));
    first.disconnect();

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, second.connect());
}

void test_probe_lifecycle_requires_current_owner()
{
    rsttest::FakeSwdTarget target;
    int first_owner = 0;
    int second_owner = 0;

    TEST_ASSERT_FALSE(target.init(&first_owner));
    TEST_ASSERT_FALSE(target.deinit(&first_owner));
    TEST_ASSERT_TRUE(target.try_acquire(&first_owner));
    TEST_ASSERT_TRUE(target.init(&first_owner));
    TEST_ASSERT_FALSE(target.release(&second_owner));
    TEST_ASSERT_TRUE(target.release(&first_owner));

    TEST_ASSERT_TRUE(target.try_acquire(&second_owner));
    TEST_ASSERT_TRUE(target.init(&second_owner));
    TEST_ASSERT_EQUAL_UINT32(1, target.init_calls());
    TEST_ASSERT_FALSE(target.deinit(&first_owner));
    TEST_ASSERT_TRUE(target.deinit(&second_owner));
    TEST_ASSERT_EQUAL_UINT32(1, target.deinit_calls());
    TEST_ASSERT_TRUE(target.release(&second_owner));
}

void test_dap_and_offline_host_share_probe_lease()
{
    rsttest::FakeSwdTarget target;
    rtslink::SwdHost host(target);
    rtslink::Dap dap(target);
    uint8_t response[16] = {};
    const uint8_t dap_connect[] = {rtslink::ID_DAP_Connect, rtslink::DAP_PORT_SWD};
    const uint8_t dap_disconnect[] = {rtslink::ID_DAP_Disconnect};
    const uint8_t swj_clock[] = {
        rtslink::ID_DAP_SWJ_Clock, 0x40, 0x42, 0x0F, 0x00
    };

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, host.set_clock(1000000));
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, host.connect());
    dap.process_command(dap_connect, response);
    TEST_ASSERT_EQUAL_UINT8(rtslink::DAP_PORT_DISABLED, response[1]);
    TEST_ASSERT_EQUAL_UINT32(1, target.init_calls());
    TEST_ASSERT_EQUAL_UINT32(0, target.deinit_calls());

    const uint32_t clock_before = target.clock_hz();
    dap.process_command(swj_clock, response);
    TEST_ASSERT_EQUAL_UINT8(rtslink::DAP_ERROR, response[1]);
    TEST_ASSERT_EQUAL_UINT32(clock_before, target.clock_hz());

    host.disconnect();
    dap.process_command(dap_connect, response);
    TEST_ASSERT_EQUAL_UINT8(rtslink::DAP_PORT_SWD, response[1]);
    TEST_ASSERT_EQUAL_UINT32(2, target.init_calls());

    TEST_ASSERT_HOST_STATUS(HostStatus::Busy, host.connect());
    TEST_ASSERT_EQUAL_UINT32(2, target.init_calls());
    dap.process_command(dap_disconnect, response);
    TEST_ASSERT_EQUAL_UINT32(2, target.deinit_calls());

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, host.connect());
}

void test_dap_preconnect_probe_command_releases_temporary_lease()
{
    rsttest::FakeSwdTarget target;
    rtslink::Dap dap(target);
    rtslink::SwdHost host(target);
    uint8_t response[16] = {};
    const uint8_t swj_clock[] = {
        rtslink::ID_DAP_SWJ_Clock, 0x40, 0x42, 0x0F, 0x00
    };

    dap.process_command(swj_clock, response);
    TEST_ASSERT_EQUAL_UINT8(rtslink::DAP_OK, response[1]);
    TEST_ASSERT_EQUAL_UINT32(1000000, target.clock_hz());
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, host.connect());
}

void test_dap_busy_swd_sequence_returns_zeroed_data()
{
    rsttest::FakeSwdTarget target;
    rtslink::SwdHost host(target);
    rtslink::Dap dap(target);
    uint8_t response[16];
    std::memset(response, 0xA5, sizeof(response));
    const uint8_t swd_sequence[] = {
        rtslink::ID_DAP_SWD_Sequence, 1,
        static_cast<uint8_t>(rtslink::SWD_SEQUENCE_DIN | 8u)
    };

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, host.connect());
    const uint32_t lengths = dap.process_command(swd_sequence, response);
    TEST_ASSERT_EQUAL_UINT32((3u << 16) | 3u, lengths);
    TEST_ASSERT_EQUAL_UINT8(rtslink::ID_DAP_SWD_Sequence, response[0]);
    TEST_ASSERT_EQUAL_UINT8(rtslink::DAP_ERROR, response[1]);
    TEST_ASSERT_EQUAL_UINT8(0, response[2]);
}

// --- debug port / access port --------------------------------------------

void test_select_write_is_cached()
{
    Fixture f;
    uint32_t value = 0;
    f.host.read_memory32(kRamBase, value); // selects AP 0 bank 0

    const uint32_t after_first = f.target.dp_select_writes();
    f.host.write_memory32(kRamBase + 4, 0x11223344u);
    f.host.read_memory32(kRamBase, value);
    TEST_ASSERT_EQUAL_UINT32(after_first, f.target.dp_select_writes());
}

void test_ap_access_selects_register_bank()
{
    Fixture f;
    uint32_t idr = 0;

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, f.host.read_ap(0, rtslink::cm::kApIdr, idr));
    TEST_ASSERT_EQUAL_HEX32(rsttest::FakeSwdTarget::kApIdr, idr);
    // IDR is bank 0xF: the bank field of SELECT mirrors address bits [7:4].
    TEST_ASSERT_EQUAL_HEX32(0xF0u, f.target.dp_select());

    // A following memory access has to switch back to bank 0.
    f.host.write_memory32(kRamBase, 0xA5A5A5A5u);
    TEST_ASSERT_EQUAL_HEX32(0u, f.target.dp_select());
}

void test_word_access_programs_csw()
{
    Fixture f;
    f.host.write_memory32(kRamBase, 0xDEADBEEFu);

    TEST_ASSERT_EQUAL_HEX32(rtslink::cm::kCswWordAccess, f.target.csw());
    TEST_ASSERT_EQUAL_HEX32(0xDEADBEEFu, f.target.word(kRamBase));
}

void test_memory32_roundtrip()
{
    Fixture f;
    uint32_t value = 0;

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok,
                            f.host.write_memory32(kRamBase + 8, 0x01234567u));
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, f.host.read_memory32(kRamBase + 8, value));
    TEST_ASSERT_EQUAL_HEX32(0x01234567u, value);
}

void test_fault_is_reported()
{
    Fixture f;
    const uint8_t data[4] = {1, 2, 3, 4};

    f.target.fault_next_ap_access();
    TEST_ASSERT_HOST_STATUS(HostStatus::TransferFault,
                            f.host.write_memory(kRamBase, data, sizeof(data)));
}

// --- target memory --------------------------------------------------------

void test_bulk_write_streams_with_auto_increment()
{
    Fixture f;
    const uint8_t data[12] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
                              0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C};

    const uint32_t csw_before = f.target.csw_writes();
    const uint32_t tar_before = f.target.tar_writes();

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok,
                            f.host.write_memory(kRamBase, data, sizeof(data)));

    // One CSW and one TAR for the whole burst: the address comes from the AP's
    // auto increment, not from the host.
    TEST_ASSERT_EQUAL_UINT32(1, f.target.csw_writes() - csw_before);
    TEST_ASSERT_EQUAL_UINT32(1, f.target.tar_writes() - tar_before);
    TEST_ASSERT_EQUAL_HEX32(le32(data), f.target.word(kRamBase));
    TEST_ASSERT_EQUAL_HEX32(le32(data + 4), f.target.word(kRamBase + 4));
    TEST_ASSERT_EQUAL_HEX32(le32(data + 8), f.target.word(kRamBase + 8));
}

void test_bulk_write_retires_posted_writes()
{
    Fixture f;
    const uint8_t data[4] = {1, 2, 3, 4};

    const uint32_t before = f.target.rdbuff_reads();
    f.host.write_memory(kRamBase, data, sizeof(data));
    TEST_ASSERT_GREATER_THAN_UINT32(before, f.target.rdbuff_reads());
}

void test_unaligned_write_keeps_neighbours()
{
    Fixture f;
    f.target.set_word(kRamBase, 0xAABBCCDDu);

    const uint8_t bytes[2] = {0x11, 0x22};
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok,
                            f.host.write_memory(kRamBase + 1, bytes, sizeof(bytes)));
    // 0xAA BB CC DD -> AA 22 11 DD: only the two bytes in the middle change.
    TEST_ASSERT_EQUAL_HEX32(0xAA2211DDu, f.target.word(kRamBase));
}

void test_unaligned_write_head_and_tail()
{
    Fixture f;
    f.target.set_word(kRamBase, 0x11223344u);

    const uint8_t bytes[6] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok,
                            f.host.write_memory(kRamBase + 2, bytes, sizeof(bytes)));

    // Two bytes merged into the first word, four streamed, nothing left over.
    TEST_ASSERT_EQUAL_HEX32(0x02013344u, f.target.word(kRamBase));
    TEST_ASSERT_EQUAL_HEX32(0x06050403u, f.target.word(kRamBase + 4));
    TEST_ASSERT_EQUAL_HEX32(0x00000000u, f.target.word(kRamBase + 8));
}

void test_unaligned_read()
{
    Fixture f;
    f.target.set_word(kRamBase, 0x04030201u);
    f.target.set_word(kRamBase + 4, 0x08070605u);
    f.target.set_word(kRamBase + 8, 0x00000A09u);

    uint8_t buffer[9] = {0};
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok,
                            f.host.read_memory(kRamBase + 1, buffer, sizeof(buffer)));
    for (uint8_t i = 0; i < sizeof(buffer); ++i) {
        TEST_ASSERT_EQUAL_HEX8(static_cast<uint8_t>(i + 2), buffer[i]);
    }
}

void test_bulk_read_matches_written_data()
{
    Fixture f;
    uint8_t written[16];
    for (uint8_t i = 0; i < sizeof(written); ++i) {
        written[i] = static_cast<uint8_t>((i * 7) + 1);
    }
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok,
                            f.host.write_memory(kRamBase, written, sizeof(written)));

    uint8_t read_back[16] = {0};
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok,
                            f.host.read_memory(kRamBase, read_back, sizeof(read_back)));
    TEST_ASSERT_EQUAL_MEMORY(written, read_back, sizeof(written));
}

void test_blob_sized_write_matches()
{
    // 1032 bytes is the size of the flash algorithm blob, the smallest block
    // that runs past a 1 KiB auto-increment window.
    Fixture f;
    static uint8_t pattern[1032];
    static uint8_t echo[1032];
    for (size_t i = 0; i < sizeof(pattern); ++i) {
        // The extra term breaks the 256-byte period, so a wrapped burst cannot
        // look like a correct one.
        pattern[i] = static_cast<uint8_t>((i * 31u) + 7u + (i >> 4u));
    }

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok,
                            f.host.write_memory(kRamBase, pattern, sizeof(pattern)));
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok,
                            f.host.read_memory(kRamBase, echo, sizeof(echo)));
    TEST_ASSERT_EQUAL_MEMORY(pattern, echo, sizeof(pattern));

    // A wrap would leave the last words at the head of the block.
    uint32_t head = 0;
    uint32_t tail = 0;
    uint32_t expect_head = 0;
    uint32_t expect_tail = 0;
    std::memcpy(&expect_head, pattern, sizeof(expect_head));
    std::memcpy(&expect_tail, &pattern[sizeof(pattern) - 4u], sizeof(expect_tail));
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, f.host.read_memory32(kRamBase, head));
    TEST_ASSERT_HOST_STATUS(
        HostStatus::Ok,
        f.host.read_memory32(kRamBase + sizeof(pattern) - 4u, tail));
    TEST_ASSERT_EQUAL_HEX32(expect_head, head);
    TEST_ASSERT_EQUAL_HEX32(expect_tail, tail);
}

void test_bulk_read_across_address_window()
{
    // The read side has the same boundary: TAR wraps back instead of moving on.
    Fixture f;
    const uint32_t base = kRamBase + 0x3F0u; // 16 bytes before the boundary
    constexpr uint32_t kWords = 8;
    for (uint32_t i = 0; i < kWords; ++i) {
        f.target.set_word(base + (i * 4u), 0xA5A50000u + i);
    }

    uint8_t buffer[kWords * 4];
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok,
                            f.host.read_memory(base, buffer, sizeof(buffer)));
    for (uint32_t i = 0; i < kWords; ++i) {
        uint32_t value = 0;
        std::memcpy(&value, &buffer[i * 4u], sizeof(value));
        TEST_ASSERT_EQUAL_HEX32(0xA5A50000u + i, value);
    }
}

// --- transfer errors ------------------------------------------------------

void test_wait_is_retried()
{
    Fixture f;
    f.target.set_wait_transfers(5);

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, f.host.write_memory32(kRamBase, 0x12345678u));
    TEST_ASSERT_EQUAL_HEX32(0x12345678u, f.target.word(kRamBase));
}

void test_wait_budget_expires()
{
    Fixture f;
    f.host.set_wait_policy(2, 0);
    f.target.set_wait_transfers(1000);

    TEST_ASSERT_HOST_STATUS(HostStatus::TransferWait,
                            f.host.write_memory32(kRamBase, 0x12345678u));
}

// --- core control ---------------------------------------------------------

void test_halt_waits_for_the_core()
{
    Fixture f;
    f.target.set_halt_polls(3);

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, f.host.halt());
    TEST_ASSERT_TRUE(f.target.halted());
    // The settle delay proves the host waited instead of assuming the core is
    // already stopped.
    TEST_ASSERT_GREATER_THAN_UINT32(0, f.target.delay_calls());
}

void test_halt_times_out()
{
    Fixture f;
    f.target.set_halt_blocked(true);

    TEST_ASSERT_HOST_STATUS(HostStatus::NotHalted, f.host.wait_halted(2));
    TEST_ASSERT_FALSE(f.target.halted());
}

void test_resume_runs_the_core()
{
    Fixture f;
    f.target.set_halt_polls(0);
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, f.host.halt());
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, f.host.resume());
    TEST_ASSERT_FALSE(f.target.halted());
}

void test_core_register_roundtrip()
{
    Fixture f;
    uint32_t value = 0;

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok,
                            f.host.write_core_register(CoreReg::Sp, 0x20001000u));
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, f.host.read_core_register(CoreReg::Sp, value));
    TEST_ASSERT_EQUAL_HEX32(0x20001000u, value);

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok,
                            f.host.write_core_register(CoreReg::Pc, 0x00000101u));
    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, f.host.read_core_register(CoreReg::Pc, value));
    TEST_ASSERT_EQUAL_HEX32(0x00000101u, value);
}

void test_reset_paths()
{
    Fixture f;

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, f.host.reset(true));
    TEST_ASSERT_EQUAL_UINT32(1, f.target.reset_pin_pulses());

    TEST_ASSERT_HOST_STATUS(HostStatus::Ok, f.host.reset(false));
    TEST_ASSERT_EQUAL_UINT32(1, f.target.system_reset_requests());
}

} // namespace

int swdhost_run_fake_target_tests()
{
    UNITY_BEGIN();
    RUN_TEST(test_connect_reports_idcode);
    RUN_TEST(test_connect_starts_the_line_properly);
    RUN_TEST(test_probe_swd_input_sequence_packs_partial_byte_lsb_first);
    RUN_TEST(test_probe_set_pins_uses_select_mask);
    RUN_TEST(test_connect_without_target);
    RUN_TEST(test_connect_rejects_useless_idcode);
    RUN_TEST(test_connect_fails_when_probe_refuses);
    RUN_TEST(test_probe_lease_excludes_other_host);
    RUN_TEST(test_probe_lifecycle_requires_current_owner);
    RUN_TEST(test_dap_and_offline_host_share_probe_lease);
    RUN_TEST(test_dap_preconnect_probe_command_releases_temporary_lease);
    RUN_TEST(test_dap_busy_swd_sequence_returns_zeroed_data);
    RUN_TEST(test_connect_clears_sticky_error);
    RUN_TEST(test_connect_without_power_ack_still_works);
    RUN_TEST(test_disconnect_releases_the_probe);
    RUN_TEST(test_clock_and_config_reach_the_probe);
    RUN_TEST(test_select_write_is_cached);
    RUN_TEST(test_ap_access_selects_register_bank);
    RUN_TEST(test_word_access_programs_csw);
    RUN_TEST(test_memory32_roundtrip);
    RUN_TEST(test_fault_is_reported);
    RUN_TEST(test_bulk_write_streams_with_auto_increment);
    RUN_TEST(test_bulk_write_retires_posted_writes);
    RUN_TEST(test_unaligned_write_keeps_neighbours);
    RUN_TEST(test_unaligned_write_head_and_tail);
    RUN_TEST(test_unaligned_read);
    RUN_TEST(test_bulk_read_matches_written_data);
    RUN_TEST(test_blob_sized_write_matches);
    RUN_TEST(test_bulk_read_across_address_window);
    RUN_TEST(test_wait_is_retried);
    RUN_TEST(test_wait_budget_expires);
    RUN_TEST(test_halt_waits_for_the_core);
    RUN_TEST(test_halt_times_out);
    RUN_TEST(test_resume_runs_the_core);
    RUN_TEST(test_core_register_roundtrip);
    RUN_TEST(test_reset_paths);
    return UNITY_END();
}

#ifndef SWDHOST_TEST_NO_MAIN
// Unity calls these; the ESP-IDF build gets weak ones from unity_compat.c, so
// they are only needed for the PC binary.
void setUp(void)
{
}

void tearDown(void)
{
}

int main()
{
    return (swdhost_run_fake_target_tests() == 0) ? 0 : 1;
}
#endif
