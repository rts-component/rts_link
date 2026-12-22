// Keil FLM (flash algorithm) parser. An FLM is an ELF32 file, so the decoding
// comes from ElfImage; this file only knows the Keil conventions:
//
//   PrgCode    algorithm code
//   PrgData    algorithm data; PrgCode and PrgData are written back to back and
//              symbol values are offsets into that combined RAM image
//   DevDscr    FlashDevice descriptor, placed right after PrgData
//
// Metadata is read through the inherited read_at()/read_section() helpers, so
// the parser never maps the whole file.

#include "flm.h"

#include <cstring>

namespace rtslink {
namespace {

// The blob is copied into the target's RAM and called there. Keil places a
// 32-byte ARM/Thumb trampoline in front of PrgCode, so entry points are
// ram_address + sizeof(header) + symbol value. Same layout the old firmware's
// FLM loader used.
constexpr uint32_t kBlobHeader[8] = {
    0xE00ABE00, 0x062D780D, 0x24084068, 0xD3000040,
    0x1E644058, 0x1C49D1FA, 0x2A001E52, 0x4770D1F2,
};
constexpr uint32_t kBlobHeaderSize = sizeof(kBlobHeader);

// FlashDevice (FlashOS.h) is ~4.2 KiB with its 512 sector entries; anything
// outside this window is not a descriptor we can use.
constexpr uint32_t kMinFlashDeviceSize = 64;
constexpr uint32_t kMaxFlashDeviceSize = 16 * 1024;

// Field offsets inside struct FlashDevice (FlashOS.h):
//   Vers 0 (u16), DevName[128] at 2, DevType 130 (u16), DevAdr 132, szDev 136,
//   szPage 140, Res 144, valEmpty 148 (u8), toProg 152, toErase 156,
//   sectors[512] at 160 — padded exactly to the 4256 bytes an FLM carries.
constexpr uint32_t kDeviceAddressOffset = 132;
constexpr uint32_t kDeviceSizeOffset = 136;
constexpr uint32_t kDevicePageSizeOffset = 140;
constexpr uint32_t kDeviceEmptyValueOffset = 148;
constexpr uint32_t kDeviceProgramTimeoutOffset = 152;
constexpr uint32_t kDeviceEraseTimeoutOffset = 156;
constexpr uint32_t kDeviceSectorsOffset = 160;
constexpr uint32_t kDeviceSectorEntrySize = 8;
constexpr uint32_t kSectorEnd = 0xFFFFFFFFu;

uint32_t align_up(uint32_t value, uint32_t alignment)
{
    return (value + alignment - 1u) & ~(alignment - 1u);
}

bool elf32_header_is_valid(const uint8_t *ident)
{
    return ident[0] == 0x7F && ident[1] == 'E' && ident[2] == 'L' && ident[3] == 'F' &&
           ident[4] == 1 && ident[5] == 1;
}

} // namespace

const FlmImage::Section *FlmImage::find_section(
    const std::vector<uint8_t> &names,
    const std::vector<Section> &sections,
    const char *name)
{
    const size_t wanted = std::strlen(name);
    for (const Section &section : sections) {
        if (section.name_offset >= names.size()) continue;
        const char *start = reinterpret_cast<const char *>(
            names.data() + section.name_offset);
        const size_t available = names.size() - section.name_offset;
        if (std::strncmp(start, name, available) == 0 && wanted == std::strlen(start)) {
            return &section;
        }
    }
    return nullptr;
}

void FlmImage::clear()
{
    blob_.clear();
    flash_device_.clear();
    sectors_.clear();
    device_address_ = 0;
    device_size_ = 0;
    page_size_ = 0;
    program_timeout_ms_ = 0;
    erase_timeout_ms_ = 0;
    empty_value_ = 0xFF;
    ram_address_ = 0x20000000;
    code_size_ = 0;
    init_ = 0;
    uninit_ = 0;
    erase_chip_ = 0;
    erase_sector_ = 0;
    program_page_ = 0;
    verify_ = 0;
}

void FlmImage::decode_device()
{
    const std::vector<uint8_t> &device = flash_device_;
    if (device.size() < kDeviceSectorsOffset) {
        return;
    }

    device_address_ = read32(device.data() + kDeviceAddressOffset);
    device_size_ = read32(device.data() + kDeviceSizeOffset);
    page_size_ = read32(device.data() + kDevicePageSizeOffset);
    empty_value_ = device[kDeviceEmptyValueOffset];
    program_timeout_ms_ = read32(device.data() + kDeviceProgramTimeoutOffset);
    erase_timeout_ms_ = read32(device.data() + kDeviceEraseTimeoutOffset);

    if (device_address_ == 0 || device_size_ == 0 || page_size_ == 0) {
        return;
    }

    std::vector<FlashSector> raw;
    for (uint32_t offset = kDeviceSectorsOffset;
         offset + kDeviceSectorEntrySize <= device.size();
         offset += kDeviceSectorEntrySize) {
        const uint32_t size = read32(device.data() + offset);
        const uint32_t address = read32(device.data() + offset + 4);
        if (size == kSectorEnd || address == kSectorEnd) {
            break;
        }
        if (size == 0) {
            return;
        }
        raw.push_back({address, size});
    }
    if (raw.empty()) {
        return;
    }

    const uint64_t device_end = static_cast<uint64_t>(device_address_) + device_size_;
    if (device_end > 0x100000000ULL) {
        return;
    }

    // Address 0 in a single-entry table is the uniform-sector shorthand.
    if (raw.size() == 1 && raw.front().address == 0) {
        const uint32_t step = raw.front().size;
        if (step == 0) {
            return;
        }
        for (uint64_t address = device_address_; address < device_end; address += step) {
            const uint64_t remaining = device_end - address;
            sectors_.push_back({static_cast<uint32_t>(address),
                                static_cast<uint32_t>(remaining < step ? remaining : step)});
        }
        return;
    }

    bool relative = raw.front().address < device_address_;
    if (!relative) {
        for (const FlashSector &sector : raw) {
            if (sector.address < device_address_ ||
                static_cast<uint64_t>(sector.address) >= device_end) {
                relative = true;
                break;
            }
        }
    }

    uint64_t expected = device_address_;
    for (const FlashSector &entry : raw) {
        const uint64_t address = relative
            ? static_cast<uint64_t>(device_address_) + entry.address
            : entry.address;
        const uint64_t size = entry.size;
        if (size == 0 || address != expected || address + size > device_end) {
            sectors_.clear();
            return;
        }
        sectors_.push_back({static_cast<uint32_t>(address), static_cast<uint32_t>(size)});
        expected = address + size;
    }
    if (expected != device_end) {
        sectors_.clear();
    }
}

bool FlmImage::load(const char *path)
{
    reset();
    clear();

    if (!open_file(path)) return false;

    uint8_t ehdr[52];
    if (!read_at(0, ehdr, sizeof(ehdr)) || !elf32_header_is_valid(ehdr)) {
        reset();
        return false;
    }

    std::vector<Section> sections;
    if (!read_sections(sections)) {
        reset();
        return false;
    }

    const uint16_t shstrndx = read16(ehdr + 50);
    if (shstrndx >= sections.size()) {
        reset();
        return false;
    }

    std::vector<uint8_t> section_names;
    if (!read_section(sections[shstrndx], section_names)) {
        reset();
        return false;
    }

    const Section *code = find_section(section_names, sections, "PrgCode");
    if (code == nullptr) {
        reset();
        return false;
    }

    std::vector<uint8_t> code_bytes;
    if (!read_section(*code, code_bytes)) {
        reset();
        return false;
    }
    if (code_bytes.size() > 0xFFFFFFFFu - kBlobHeaderSize) {
        reset();
        return false;
    }
    code_size_ = static_cast<uint32_t>(code_bytes.size());

    std::vector<uint8_t> data_bytes;
    const Section *data = find_section(section_names, sections, "PrgData");
    if (data != nullptr && !read_section(*data, data_bytes)) {
        reset();
        return false;
    }

    // Header + PrgCode + PrgData, padded to a word boundary like Keil's loader.
    blob_.reserve(kBlobHeaderSize + code_bytes.size() + data_bytes.size() + 4);
    blob_.resize(kBlobHeaderSize);
    std::memcpy(blob_.data(), kBlobHeader, kBlobHeaderSize);
    blob_.insert(blob_.end(), code_bytes.begin(), code_bytes.end());
    blob_.insert(blob_.end(), data_bytes.begin(), data_bytes.end());
    blob_.resize(align_up(static_cast<uint32_t>(blob_.size()), 4), 0);

    // Keep the inherited ELF view usable: one segment at the RAM address.
    ElfSegment segment;
    segment.address = ram_address_;
    segment.offset = 0;
    segment.size = static_cast<uint32_t>(blob_.size());
    segments_.push_back(segment);
    entry_address_ = ram_address_;

    std::vector<Symbol> symbols;
    if (!read_symbols(sections, symbols)) {
        reset();
        return false;
    }

    const Section *symtab = nullptr;
    for (const Section &section : sections) {
        if (section.type == 2) {
            symtab = &section;
            break;
        }
    }
    if (symtab == nullptr || symtab->link >= sections.size()) {
        reset();
        return false;
    }

    std::vector<uint8_t> symbol_names;
    if (!read_section(sections[symtab->link], symbol_names)) {
        reset();
        return false;
    }

    // FlashDevice has its own DevDscr section, but Keil writes PrgCode,
    // PrgData and DevDscr back to back, so the symbol value is an offset from
    // the start of PrgCode's file position.
    const Symbol *flash_device = find_symbol(symbol_names, symbols, "FlashDevice");
    if (flash_device != nullptr &&
        flash_device->size >= kMinFlashDeviceSize &&
        flash_device->size <= kMaxFlashDeviceSize) {
        const uint32_t start = code->offset + flash_device->value;
        if (start <= file_size_ && flash_device->size <= file_size_ - start) {
            flash_device_.resize(flash_device->size);
            if (!read_at(start, flash_device_.data(), flash_device_.size())) {
                flash_device_.clear();
            }
        }
    }

    decode_device();

    auto set_entry = [&](const char *name, uint32_t &address) {
        const Symbol *symbol = find_symbol(symbol_names, symbols, name);
        if (symbol != nullptr) {
            address = ram_address_ + kBlobHeaderSize + symbol->value;
        }
    };
    set_entry("Init", init_);
    set_entry("UnInit", uninit_);
    set_entry("EraseChip", erase_chip_);
    set_entry("EraseSector", erase_sector_);
    set_entry("ProgramPage", program_page_);
    set_entry("Verify", verify_);

    loaded_ = true;
    return true;
}

bool FlmImage::covers(uint32_t address, uint32_t size) const
{
    if (size == 0) {
        return true;
    }
    if (device_size_ == 0) {
        return false;
    }
    const uint64_t start = address;
    const uint64_t end = static_cast<uint64_t>(address) + size;
    const uint64_t base = device_address_;
    const uint64_t limit = base + device_size_;
    return (start >= base) && (end <= limit);
}

} // namespace rtslink
