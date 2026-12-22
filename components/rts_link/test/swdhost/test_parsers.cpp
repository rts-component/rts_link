// PC-side tests for the standalone FLM / ELF / HEX parsers. They use the
// firmware files shipped in components/rts_link/test, so this suite is not
// compiled into the device self-test.

#include <cstdint>
#include <cstring>
#include <vector>

#include "unity.h"

#include "elf.h"
#include "flm.h"
#include "hex.h"

#ifndef RTS_LINK_TEST_DATA_DIR
#error "RTS_LINK_TEST_DATA_DIR must point at components/rts_link/test"
#endif

namespace {

constexpr const char *kFlmPath = RTS_LINK_TEST_DATA_DIR "/PY32F040xx_64.FLM";
constexpr const char *kHexPath =
    RTS_LINK_TEST_DATA_DIR "/SmartGlassFilm-V0.0.2-1d71236-CheckSum(0x8F8D).hex";

void test_flm_parses_flash_device_geometry()
{
    rtslink::FlmImage flm;
    TEST_ASSERT_TRUE(flm.load(kFlmPath));

    TEST_ASSERT_EQUAL_UINT32(0x20000000u, flm.blob_address());
    TEST_ASSERT_EQUAL_UINT32(1032u, flm.blob().size());
    TEST_ASSERT_EQUAL_UINT32(0x20000400u, flm.static_base());
    TEST_ASSERT_EQUAL_UINT32(0x200001A9u, flm.init());
    TEST_ASSERT_EQUAL_UINT32(0x20000205u, flm.uninit());
    TEST_ASSERT_EQUAL_UINT32(0x200002ADu, flm.erase_sector());
    TEST_ASSERT_EQUAL_UINT32(0x20000323u, flm.program_page());
    TEST_ASSERT_EQUAL_UINT32(0u, flm.verify());

    TEST_ASSERT_EQUAL_UINT32(0x08000000u, flm.device_address());
    TEST_ASSERT_EQUAL_UINT32(65536u, flm.device_size());
    TEST_ASSERT_EQUAL_UINT32(256u, flm.page_size());
    TEST_ASSERT_EQUAL_HEX8(0xFFu, flm.empty_value());
    TEST_ASSERT_EQUAL_UINT32(600u, flm.program_timeout_ms());
    TEST_ASSERT_EQUAL_UINT32(6000u, flm.erase_timeout_ms());

    TEST_ASSERT_EQUAL_UINT32(8u, flm.sectors().size());
    TEST_ASSERT_EQUAL_UINT32(0x08000000u, flm.sectors()[0].address);
    TEST_ASSERT_EQUAL_UINT32(8192u, flm.sectors()[0].size);
    TEST_ASSERT_EQUAL_UINT32(0x0800E000u, flm.sectors()[7].address);
}

void test_flm_range_check_rejects_outside_addresses()
{
    rtslink::FlmImage flm;
    TEST_ASSERT_TRUE(flm.load(kFlmPath));

    TEST_ASSERT_TRUE(flm.covers(0x08000000u, 65536u));
    TEST_ASSERT_TRUE(flm.covers(0x08000000u, 12200u));
    TEST_ASSERT_TRUE(flm.covers(0x0800E000u, 4096u));
    TEST_ASSERT_FALSE(flm.covers(0x08000000u, 65537u));
    TEST_ASSERT_FALSE(flm.covers(0x08010000u, 4u));
    TEST_ASSERT_FALSE(flm.covers(0x07FFFF00u, 512u));
    TEST_ASSERT_FALSE(flm.covers(0xFFFFFF00u, 512u));
    TEST_ASSERT_TRUE(flm.covers(0x08010000u, 0u));
}

void test_elf_loads_flm_segments()
{
    rtslink::ElfImage elf;
    TEST_ASSERT_TRUE(elf.load(kFlmPath));
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1u, elf.segments().size());
    TEST_ASSERT_TRUE(elf.segments()[0].offset <= 18548u);
}

void test_hex_rejects_missing_file()
{
    std::vector<rtslink::HexSegment> segments;
    TEST_ASSERT_FALSE(rtslink::parse_hex(RTS_LINK_TEST_DATA_DIR "/missing.hex", segments));
    TEST_ASSERT_TRUE(segments.empty());
}

void test_hex_parses_into_one_segment_with_expected_checksum()
{
    std::vector<rtslink::HexSegment> segments;
    TEST_ASSERT_TRUE(rtslink::parse_hex(kHexPath, segments));

    TEST_ASSERT_EQUAL_UINT32(1u, segments.size());
    TEST_ASSERT_EQUAL_UINT32(0x08000000u, segments[0].address);
    TEST_ASSERT_EQUAL_UINT32(12200u, segments[0].data.size());
    TEST_ASSERT_EQUAL_HEX32(0x000F8F8Du, rtslink::hex_checksum(segments));
    TEST_ASSERT_EQUAL_HEX32(0x8F8Du, rtslink::hex_checksum(segments) & 0xFFFFu);
}

} // namespace

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_flm_parses_flash_device_geometry);
    RUN_TEST(test_flm_range_check_rejects_outside_addresses);
    RUN_TEST(test_elf_loads_flm_segments);
    RUN_TEST(test_hex_rejects_missing_file);
    RUN_TEST(test_hex_parses_into_one_segment_with_expected_checksum);
    return UNITY_END();
}

void setUp(void)
{
}

void tearDown(void)
{
}
