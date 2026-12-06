#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace rtslink {

// Where a loadable region lives inside the file. The bytes themselves are never
// held in RAM: firmware can be several megabytes, so callers stream them with
// read_segment() one page at a time.
struct ElfSegment {
    uint32_t address = 0;
    uint32_t offset = 0;
    uint32_t size = 0;
};

// Parsed ELF32 image: the loadable segments plus the entry point.
//
// load() only reads the headers and keeps the file open, so the memory cost is
// one header plus one descriptor per PT_LOAD, regardless of image size.
// Construction cannot report errors on this target (-fno-exceptions), hence
// load() instead of a throwing constructor.
//
// The protected half is the ELF32 reader itself. An FLM is an ELF, so FlmImage
// derives from this class and reuses the decoding.
class ElfImage {
public:
    ElfImage() = default;
    ~ElfImage();

    ElfImage(const ElfImage &) = delete;
    ElfImage &operator=(const ElfImage &) = delete;

    // Parses the PT_LOAD segments of an ELF32 file (.elf / .axf).
    bool load(const char *path);
    void close();

    bool loaded() const { return loaded_; }
    const std::vector<ElfSegment> &segments() const { return segments_; }
    uint32_t entry_address() const { return entry_address_; }

    // Streams up to `length` bytes of segment `index`, starting `offset` bytes
    // into it. Returns the number of bytes read (0 past the end or on error).
    size_t read_segment(size_t index, uint32_t offset, uint8_t *buffer,
                        size_t length) const;

protected:
    struct Section {
        uint32_t name_offset;
        uint32_t type;
        uint32_t offset;
        uint32_t size;
        uint32_t link;
        uint32_t entry_size;
    };

    struct Symbol {
        uint32_t name_offset;
        uint32_t value;
        uint32_t size;
        uint16_t section_index; // 0 = undefined (no body in this file)
    };

    static uint16_t read16(const uint8_t *p);
    static uint32_t read32(const uint8_t *p);

    bool open_file(const char *path);
    bool read_at(uint32_t offset, void *buffer, size_t length) const;

    bool read_sections(std::vector<Section> &sections) const;
    bool read_symbols(const std::vector<Section> &sections,
                      std::vector<Symbol> &symbols) const;

    // Reads a whole section into memory. Only for small metadata sections: the
    // string and symbol tables of an FLM, never firmware payloads.
    bool read_section(const Section &section, std::vector<uint8_t> &out) const;

    // Symbol lookup by exact name; nullptr when absent.
    static const Symbol *find_symbol(const std::vector<uint8_t> &strings,
                                     const std::vector<Symbol> &symbols,
                                     const char *name);

    void reset();

    FILE *fp_ = nullptr;
    uint32_t file_size_ = 0;
    bool loaded_ = false;
    std::vector<ElfSegment> segments_;
    uint32_t entry_address_ = 0;
};

} // namespace rtslink
