#include "firmware_image.h"

#include <cstring>

namespace rtslink {
namespace {

bool has_extension(const char *path, const char *upper, const char *lower)
{
    if (path == nullptr) return false;
    const size_t length = std::strlen(path);
    if (length < 4) return false;
    return (std::strcmp(path + length - 4, upper) == 0) ||
           (std::strcmp(path + length - 4, lower) == 0);
}

} // namespace

bool FirmwareImage::supports(const char *path)
{
    return has_extension(path, ".HEX", ".hex") ||
           has_extension(path, ".ELF", ".elf") ||
           has_extension(path, ".AXF", ".axf");
}

bool FirmwareImage::load(const char *path)
{
    if (!supports(path)) return false;

    is_hex_ = has_extension(path, ".HEX", ".hex");
    if (is_hex_) {
        elf_image_.close();
        return parse_hex(path, hex_segments_);
    }

    hex_segments_.clear();
    return elf_image_.load(path);
}

size_t FirmwareImage::region_count() const
{
    return is_hex_ ? hex_segments_.size() : elf_image_.segments().size();
}

uint32_t FirmwareImage::region_address(size_t index) const
{
    return is_hex_ ? hex_segments_[index].address :
                     elf_image_.segments()[index].address;
}

uint32_t FirmwareImage::region_size(size_t index) const
{
    return is_hex_ ? static_cast<uint32_t>(hex_segments_[index].data.size()) :
                     elf_image_.segments()[index].size;
}

size_t FirmwareImage::read(size_t index, uint32_t offset, uint8_t *buffer,
                           size_t length) const
{
    if (!is_hex_) {
        return elf_image_.read_segment(index, offset, buffer, length);
    }

    const std::vector<uint8_t> &data = hex_segments_[index].data;
    if (offset >= data.size()) return 0;
    const size_t available = data.size() - offset;
    const size_t wanted = (length < available) ? length : available;
    std::memcpy(buffer, data.data() + offset, wanted);
    return wanted;
}

size_t FirmwareImage::total_size() const
{
    size_t total = 0;
    for (size_t i = 0; i < region_count(); ++i) {
        total += region_size(i);
    }
    return total;
}

} // namespace rtslink
