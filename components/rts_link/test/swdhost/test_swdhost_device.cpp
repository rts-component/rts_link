// On-device self test for the SwdHost layer, reachable as hosttest() from the
// script console.
//
// Two Unity suites run in one go:
//
//   1. the fake-target suite from components/rts_link/test/swdhost, the exact
//      same code the PC build runs, which checks the protocol logic;
//   2. a hardware suite that drives the real target on the SWD pins: IDCODE,
//      CPUID through the AP, halt handshake, RAM round-trips (8 bytes and the
//      1032-byte flash-algorithm blob size), core register access, resume.
//
// The hardware suite borrows target RAM and resets the target at the end, so it
// can be repeated without reflashing.

#include "test_swdhost_device.h"

#include <cstdint>
#include <cstring>

#include "esp_log.h"
#include "esp_timer.h"
#include "unity.h"

#include "debug_cm.h"
#include "probe.h"
#include "swdhost.h"
#include "test_swdhost_support.h"

extern "C" {
#include "PikaObj.h"
#include "PikaPlatform.h"
}

namespace {

const char *kTag = "swdhost_test";

rtslink::Probe *g_probe = nullptr;
rtslink::SwdHost *g_host = nullptr;

// RAM the hardware suite borrows. 0x20000000 is where the flash algorithm blob
// gets uploaded later, so exercising it is exactly what flashing does.
constexpr uint32_t kRamBase = 0x20000000;
constexpr uint32_t kRamWords = 0x20000800;
constexpr uint32_t kClockHz = 1000000;
constexpr size_t kBlobSize = 1032;

uint64_t now_us()
{
    return static_cast<uint64_t>(esp_timer_get_time());
}

// --- hardware suite -------------------------------------------------------

void test_hw_connect()
{
    TEST_ASSERT_NOT_NULL(g_host);
    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok, g_host->connect());
    TEST_ASSERT_TRUE(g_host->connected());
    TEST_ASSERT_NOT_EQUAL(0u, g_host->idcode());
    TEST_ASSERT_NOT_EQUAL(0xFFFFFFFFu, g_host->idcode());
    ESP_LOGI(kTag, "target idcode=0x%08X", static_cast<unsigned>(g_host->idcode()));
}

void test_hw_cpuid()
{
    uint32_t cpuid = 0;
    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok,
                            g_host->read_memory32(rtslink::cm::kCpuidAddress, cpuid));
    TEST_ASSERT_NOT_EQUAL(0u, cpuid);
    TEST_ASSERT_NOT_EQUAL(0xFFFFFFFFu, cpuid);
    ESP_LOGI(kTag, "target cpuid=0x%08X", static_cast<unsigned>(cpuid));
}

void test_hw_halt()
{
    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok, g_host->halt());

    bool halted = false;
    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok, g_host->is_halted(halted));
    TEST_ASSERT_TRUE(halted);
}

void test_hw_ram_words()
{
    // Two words at the start of a burst: the smallest case the flash algorithm
    // upload depends on.
    const uint32_t words[2] = {0xE00ABE00u, 0x062D780Du};
    uint32_t read_words[2] = {0, 0};

    TEST_ASSERT_HOST_STATUS(
        rtslink::HostStatus::Ok,
        g_host->write_memory(kRamWords, reinterpret_cast<const uint8_t *>(words),
                             sizeof(words)));
    TEST_ASSERT_HOST_STATUS(
        rtslink::HostStatus::Ok,
        g_host->read_memory(kRamWords, reinterpret_cast<uint8_t *>(read_words),
                            sizeof(read_words)));
    TEST_ASSERT_EQUAL_HEX32(words[0], read_words[0]);
    TEST_ASSERT_EQUAL_HEX32(words[1], read_words[1]);
}

// First memory access right after halt, both ways of writing it: the algorithm
// upload is the first thing the flasher does, and a lost first word there hangs
// the algorithm.
void test_hw_ram_first_access()
{
    uint32_t value = 0;

    // Single word through CSW/TAR/DRW.
    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok,
                            g_host->write_memory32(kRamBase, 0xE00ABE00u));
    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok,
                            g_host->read_memory32(kRamBase, value));
    TEST_ASSERT_EQUAL_HEX32(0xE00ABE00u, value);

    // Two words as a stream burst.
    const uint32_t words[2] = {0x062D780Du, 0x24084068u};
    uint32_t read_words[2] = {0, 0};
    TEST_ASSERT_HOST_STATUS(
        rtslink::HostStatus::Ok,
        g_host->write_memory(kRamBase, reinterpret_cast<const uint8_t *>(words),
                             sizeof(words)));
    TEST_ASSERT_HOST_STATUS(
        rtslink::HostStatus::Ok,
        g_host->read_memory(kRamBase, reinterpret_cast<uint8_t *>(read_words),
                            sizeof(read_words)));
    TEST_ASSERT_EQUAL_HEX32(words[0], read_words[0]);
    TEST_ASSERT_EQUAL_HEX32(words[1], read_words[1]);
}

void test_hw_ram_blob()
{
    static uint8_t pattern[kBlobSize];
    static uint8_t echo[kBlobSize];
    for (size_t i = 0; i < kBlobSize; ++i) {
        // The extra term breaks the 256-byte period, so a burst that wraps at
        // the 1 KiB auto-increment boundary cannot compare equal.
        pattern[i] = static_cast<uint8_t>((i * 31u) + 7u + (i >> 4u));
    }

    const uint64_t write_start = now_us();
    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok,
                            g_host->write_memory(kRamBase, pattern, kBlobSize));
    const uint64_t write_us = now_us() - write_start;

    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok,
                            g_host->read_memory(kRamBase, echo, kBlobSize));
    TEST_ASSERT_EQUAL_MEMORY(pattern, echo, kBlobSize);

    // 258 words: two SWD transfers each, plus the CSW/TAR setup.
    ESP_LOGI(kTag, "1032-byte write took %u us", static_cast<unsigned>(write_us));
}

void test_hw_core_registers()
{
    uint32_t value = 0;

    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok,
                            g_host->write_core_register(rtslink::CoreReg::R12, 0xC0FFEE00u));
    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok,
                            g_host->read_core_register(rtslink::CoreReg::R12, value));
    TEST_ASSERT_EQUAL_HEX32(0xC0FFEE00u, value);

    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok,
                            g_host->write_core_register(rtslink::CoreReg::Sp, 0x20001000u));
    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok,
                            g_host->read_core_register(rtslink::CoreReg::Sp, value));
    TEST_ASSERT_EQUAL_HEX32(0x20001000u, value);
}

void test_hw_resume()
{
    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok, g_host->resume());

    bool halted = true;
    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok, g_host->is_halted(halted));
    TEST_ASSERT_FALSE(halted);
}

void test_hw_reconnect()
{
    g_host->disconnect();
    TEST_ASSERT_HOST_STATUS(rtslink::HostStatus::Ok, g_host->connect());
}

int run_hardware_suite(rtslink::Probe &probe)
{
    rtslink::SwdHost host(probe);
    host.set_clock(kClockHz);
    host.set_wait_policy(1000, 2000000);
    g_host = &host;

    UNITY_BEGIN();
    RUN_TEST(test_hw_connect);
    RUN_TEST(test_hw_cpuid);
    RUN_TEST(test_hw_halt);
    RUN_TEST(test_hw_ram_first_access);
    RUN_TEST(test_hw_ram_words);
    RUN_TEST(test_hw_ram_blob);
    RUN_TEST(test_hw_core_registers);
    RUN_TEST(test_hw_resume);
    RUN_TEST(test_hw_reconnect);
    const int failures = UNITY_END();
    g_host = nullptr;

    // Leave the target and the pins the way the application expects them.
    host.resume();
    host.reset(true);
    host.disconnect();
    probe.init();

    return failures;
}

void cmd_hosttest(PikaObj *self, Args *args)
{
    (void)self;
    if (g_probe == nullptr) {
        method_returnInt(args, -2);
        return;
    }

    const uint64_t start = now_us();

    ESP_LOGI(kTag, "=== fake target suite (protocol logic) ===");
    const int fake_failures = swdhost_run_fake_target_tests();

    ESP_LOGI(kTag, "=== hardware suite (real target) ===");
    const int hardware_failures = run_hardware_suite(*g_probe);

    const int total = fake_failures + hardware_failures;
    ESP_LOGI(kTag, "hosttest: fake=%d hardware=%d failure(s) -> %s (%u ms)",
             fake_failures, hardware_failures, (total == 0) ? "PASS" : "FAIL",
             static_cast<unsigned>((now_us() - start) / 1000u));
    method_returnInt(args, total);
}

} // namespace

int swdhost_selftest_run(rtslink::Probe &probe)
{
    return run_hardware_suite(probe);
}

void swdhost_selftest_init(void *probe)
{
    g_probe = static_cast<rtslink::Probe *>(probe);
}

void swdhost_selftest_register_commands(void *root_ptr)
{
    PikaObj *root = static_cast<PikaObj *>(root_ptr);
    if (root == nullptr) {
        return;
    }

    static char name[] = "hosttest";
    static char args_text[] = "";
    class_defineMethod(root, name, args_text, cmd_hosttest);
}
