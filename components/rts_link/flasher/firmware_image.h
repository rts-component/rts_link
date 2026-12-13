#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "elf.h"
#include "hex.h"

namespace rtslink {

// HEX is decoded into memory; ELF/AXF segments are streamed from the file.
class FirmwareImage {
public:
    static bool supports(const char *path);

    bool load(const char *path);
    size_t region_count() const;
    uint32_t region_address(size_t index) const;
    uint32_t region_size(size_t index) const;
    size_t read(size_t index, uint32_t offset, uint8_t *buffer,
                size_t length) const;
    size_t total_size() const;

private:
    bool is_hex_ = false;
    std::vector<HexSegment> hex_segments_;
    ElfImage elf_image_;
};

} // namespace rtslink
