#pragma once

#include <cstdint>
#include <vector>

namespace rtslink {

struct HexSegment {
    uint32_t address = 0;
    std::vector<uint8_t> data;
};

bool parse_hex(const char *path, std::vector<HexSegment> &segments);
uint32_t hex_checksum(const std::vector<HexSegment> &segments);

} // namespace rtslink
