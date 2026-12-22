#pragma once

#include <cstdint>
#include <vector>

#include "elf.h"

namespace rtslink {

// One entry of the FlashDevice sector table: a range that can be erased as a
// unit. The table is what the erase step walks, so it has to be parsed rather
// than assumed (sector sizes are not always uniform).
struct FlashSector {
    uint32_t address = 0;
    uint32_t size = 0;
};

// A Keil flash algorithm: an ELF32 file plus the pieces the debugger needs.
//
// It derives from ElfImage because FLM *is* ELF. Unlike firmware images an FLM
// is tiny (a few KiB), so the algorithm blob — the 32-byte header plus PrgCode
// and PrgData — is kept in memory: it has to be copied into the target's RAM as
// a unit before any of its entry points can be called.
class FlmImage : public ElfImage {
public:
    // Parses PrgCode/PrgData plus the FlashDevice and entry-point symbols.
    // File contents are streamed; only the blob and descriptor are kept.
    bool load(const char *path);

    const std::vector<uint8_t> &blob() const { return blob_; }
    uint32_t blob_address() const { return ram_address_; }
    const std::vector<uint8_t> &flash_device() const { return flash_device_; }
    uint32_t ram_address() const { return ram_address_; }
    uint32_t init() const { return init_; }
    uint32_t uninit() const { return uninit_; }
    uint32_t erase_chip() const { return erase_chip_; }
    uint32_t erase_sector() const { return erase_sector_; }
    uint32_t program_page() const { return program_page_; }
    uint32_t verify() const { return verify_; }

    // R9 points to PrgData, which starts after the 32-byte header and PrgCode.
    // This is deliberately not the end of the uploaded blob.
    uint32_t static_base() const
    {
        return ram_address_ + kBlobHeaderSize + code_size_;
    }

    // Geometry and timing out of the FlashDevice descriptor.
    uint32_t device_address() const { return device_address_; }
    uint32_t device_size() const { return device_size_; }
    uint32_t page_size() const { return page_size_; }
    uint32_t program_timeout_ms() const { return program_timeout_ms_; }
    uint32_t erase_timeout_ms() const { return erase_timeout_ms_; }
    // Value an erased flash byte reads as (FlashDevice.valEmpty).
    uint8_t empty_value() const { return empty_value_; }
    const std::vector<FlashSector> &sectors() const { return sectors_; }

    // True when [address, address + size) lies inside the device described by
    // the FLM. Used to reject images before touching the target.
    bool covers(uint32_t address, uint32_t size) const;

private:
    static const Section *find_section(const std::vector<uint8_t> &names,
                                       const std::vector<Section> &sections,
                                       const char *name);

    void clear();
    void decode_device();

    static constexpr uint32_t kBlobHeaderSize = 32;

    std::vector<uint8_t> blob_;
    std::vector<uint8_t> flash_device_;
    std::vector<FlashSector> sectors_;
    uint32_t device_address_ = 0;
    uint32_t device_size_ = 0;
    uint32_t page_size_ = 0;
    uint32_t program_timeout_ms_ = 0;
    uint32_t erase_timeout_ms_ = 0;
    uint8_t empty_value_ = 0xFF;
    uint32_t ram_address_ = 0x20000000;
    uint32_t code_size_ = 0;
    uint32_t init_ = 0;
    uint32_t uninit_ = 0;
    uint32_t erase_chip_ = 0;
    uint32_t erase_sector_ = 0;
    uint32_t program_page_ = 0;
    uint32_t verify_ = 0;
};

} // namespace rtslink
