#include "elf.h"

#include <cstring>

namespace rtslink {

namespace {
constexpr uint32_t kEhdrSize = 52;
constexpr uint32_t kPhdrSize = 32;
constexpr uint32_t kShdrSize = 40;
} // namespace

ElfImage::~ElfImage()
{
    close();
}

void ElfImage::reset()
{
    close();
    file_size_ = 0;
    loaded_ = false;
    segments_.clear();
    entry_address_ = 0;
}

void ElfImage::close()
{
    if (fp_ != nullptr) {
        std::fclose(fp_);
        fp_ = nullptr;
    }
}

uint16_t ElfImage::read16(const uint8_t *p)
{
    return static_cast<uint16_t>(p[0]) |
           (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ElfImage::read32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

bool ElfImage::open_file(const char *path)
{
    if (path == nullptr) return false;

    fp_ = std::fopen(path, "rb");
    if (fp_ == nullptr) return false;

    if (std::fseek(fp_, 0, SEEK_END) != 0) {
        close();
        return false;
    }
    const long length = std::ftell(fp_);
    if (length < 0) {
        close();
        return false;
    }
    file_size_ = static_cast<uint32_t>(length);
    return true;
}

bool ElfImage::read_at(uint32_t offset, void *buffer, size_t length) const
{
    if ((fp_ == nullptr) || (length == 0)) return length == 0;
    if (offset > file_size_ || length > file_size_ - offset) return false;
    if (std::fseek(fp_, static_cast<long>(offset), SEEK_SET) != 0) return false;
    return std::fread(buffer, 1, length, fp_) == length;
}

bool ElfImage::read_sections(std::vector<Section> &sections) const
{
    uint8_t ehdr_tail[24]; // e_shoff .. e_shstrndx, see ELF32 header layout
    if (!read_at(32, ehdr_tail, sizeof(ehdr_tail))) return false;

    const uint32_t offset = read32(ehdr_tail + 0);  // e_shoff
    const uint16_t count = read16(ehdr_tail + 16);  // e_shnum

    if (count == 0 || offset > file_size_ ||
        static_cast<size_t>(count) * kShdrSize > file_size_ - offset) {
        return false;
    }

    uint8_t raw[kShdrSize];
    sections.reserve(count);
    for (uint16_t i = 0; i < count; ++i) {
        if (!read_at(offset + static_cast<uint32_t>(i) * kShdrSize, raw, sizeof(raw))) {
            return false;
        }
        Section section{};
        section.name_offset = read32(raw + 0);
        section.type = read32(raw + 4);
        section.offset = read32(raw + 16);
        section.size = read32(raw + 20);
        section.link = read32(raw + 24);
        section.entry_size = read32(raw + 36);
        sections.push_back(section);
    }
    return true;
}

bool ElfImage::read_symbols(const std::vector<Section> &sections,
                            std::vector<Symbol> &symbols) const
{
    const Section *symtab = nullptr;
    for (const Section &section : sections) {
        if (section.type == 2) { // SHT_SYMTAB
            symtab = &section;
            break;
        }
    }
    if (symtab == nullptr || symtab->link >= sections.size()) return false;
    if (symtab->offset > file_size_ ||
        symtab->size > file_size_ - symtab->offset ||
        symtab->entry_size < 16 ||
        symtab->size % symtab->entry_size != 0) {
        return false;
    }

    const Section &strings = sections[symtab->link];
    if (strings.offset > file_size_ ||
        strings.size > file_size_ - strings.offset) return false;

    // Symbol tables of an FLM are tens of entries; this is metadata, not
    // firmware payload.
    const size_t count = symtab->size / symtab->entry_size;
    symbols.reserve(count);
    uint8_t raw[16];
    for (size_t i = 0; i < count; ++i) {
        const uint32_t at = symtab->offset + static_cast<uint32_t>(i) * symtab->entry_size;
        if (!read_at(at, raw, sizeof(raw))) return false;

        Symbol symbol{};
        symbol.name_offset = read32(raw + 0);
        symbol.value = read32(raw + 4);
        symbol.size = read32(raw + 8);
        symbol.section_index = read16(raw + 14);
        // Undefined symbols have no body: taking their value would invent an
        // entry point that does not exist.
        if ((symbol.section_index != 0) && (symbol.name_offset < strings.size)) {
            symbols.push_back(symbol);
        }
    }
    return true;
}

bool ElfImage::read_section(const Section &section, std::vector<uint8_t> &out) const
{
    if (section.offset > file_size_ ||
        section.size > file_size_ - section.offset) return false;

    out.resize(section.size);
    if (out.empty()) return true;
    return read_at(section.offset, out.data(), out.size());
}

const ElfImage::Symbol *ElfImage::find_symbol(const std::vector<uint8_t> &strings,
                                              const std::vector<Symbol> &symbols,
                                              const char *name)
{
    const size_t wanted = std::strlen(name);
    for (const Symbol &symbol : symbols) {
        if (symbol.name_offset >= strings.size()) continue;
        const char *start = reinterpret_cast<const char *>(
            strings.data() + symbol.name_offset);
        const size_t available = strings.size() - symbol.name_offset;
        if (std::strncmp(start, name, available) == 0 && wanted == std::strlen(start)) {
            return &symbol;
        }
    }
    return nullptr;
}

size_t ElfImage::read_segment(size_t index, uint32_t offset, uint8_t *buffer,
                              size_t length) const
{
    if (index >= segments_.size()) return 0;

    const ElfSegment &segment = segments_[index];
    if (offset >= segment.size) return 0;

    const size_t remaining = static_cast<size_t>(segment.size) - offset;
    const size_t wanted = (length < remaining) ? length : remaining;
    if (wanted == 0) return 0;
    if (!read_at(segment.offset + offset, buffer, wanted)) return 0;
    return wanted;
}

bool ElfImage::load(const char *path)
{
    reset();
    if (!open_file(path)) return false;

    uint8_t ehdr[kEhdrSize];
    if (!read_at(0, ehdr, sizeof(ehdr))) {
        reset();
        return false;
    }
    // 0x7F 'E' 'L' 'F', EI_CLASS == ELFCLASS32, EI_DATA == ELFDATA2LSB.
    if (ehdr[0] != 0x7F || ehdr[1] != 'E' || ehdr[2] != 'L' || ehdr[3] != 'F' ||
        ehdr[4] != 1 || ehdr[5] != 1) {
        reset();
        return false;
    }

    entry_address_ = read32(ehdr + 24);
    const uint32_t phoff = read32(ehdr + 28);
    const uint16_t phentsize = read16(ehdr + 42);
    const uint16_t phnum = read16(ehdr + 44);
    if (phentsize < kPhdrSize || phnum == 0 ||
        phoff > file_size_ ||
        static_cast<size_t>(phnum) * phentsize > file_size_ - phoff) {
        reset();
        return false;
    }

    uint8_t raw[kPhdrSize];
    for (uint16_t i = 0; i < phnum; ++i) {
        const uint32_t at = phoff + static_cast<uint32_t>(i) * phentsize;
        if (!read_at(at, raw, sizeof(raw))) {
            reset();
            return false;
        }

        const uint32_t type = read32(raw + 0);
        const uint32_t offset = read32(raw + 4);
        const uint32_t address = read32(raw + 8);
        const uint32_t size = read32(raw + 16);

        if (type != 1 || size == 0) continue; // PT_LOAD
        if (offset > file_size_ || size > file_size_ - offset) {
            reset();
            return false;
        }

        ElfSegment segment;
        segment.address = address;
        segment.offset = offset;
        segment.size = size;
        segments_.push_back(segment);
    }

    loaded_ = !segments_.empty();
    if (!loaded_) reset();
    return loaded_;
}

} // namespace rtslink
