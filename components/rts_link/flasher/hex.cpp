#include "hex.h"

#include <cstdio>
#include <cstring>
#include <utility>

namespace rtslink {
namespace {

int hex_value(char value)
{
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    return -1;
}

bool hex_bytes(const char *text, size_t count, uint8_t *output)
{
    for (size_t i = 0; i < count; ++i) {
        const int high = hex_value(text[i * 2]);
        const int low = hex_value(text[i * 2 + 1]);
        if (high < 0 || low < 0) return false;
        output[i] = static_cast<uint8_t>((high << 4) | low);
    }
    return true;
}

} // namespace

bool parse_hex(const char *path, std::vector<HexSegment> &segments)
{
    segments.clear();
    FILE *file = std::fopen(path, "rb");
    if (file == nullptr) return false;

    char line[1024];
    uint32_t linear_address = 0;
    uint32_t segment_address = 0;
    bool eof_record = false;
    bool parsed = false;

    while (std::fgets(line, sizeof(line), file) != nullptr) {
        size_t length = std::strlen(line);
        while (length != 0 &&
               (line[length - 1] == '\r' || line[length - 1] == '\n')) {
            line[--length] = '\0';
        }
        if (length == 0) continue;
        if (line[0] != ':' || (length - 1) % 2 != 0) {
            std::fclose(file);
            return false;
        }

        const size_t byte_count = (length - 1) / 2;
        std::vector<uint8_t> record(byte_count);
        if (!hex_bytes(line + 1, byte_count, record.data()) || byte_count < 5) {
            std::fclose(file);
            return false;
        }

        uint8_t checksum = 0;
        for (uint8_t byte : record) checksum += byte;
        if (checksum != 0) {
            std::fclose(file);
            return false;
        }

        const uint8_t count = record[0];
        if (byte_count != static_cast<size_t>(count) + 5) {
            std::fclose(file);
            return false;
        }

        const uint16_t address =
            static_cast<uint16_t>(record[1]) << 8 |
            static_cast<uint16_t>(record[2]);
        const uint8_t type = record[3];

        if (type == 0x00) {
            const uint32_t absolute =
                (linear_address << 16) + segment_address + address;
            if (!segments.empty() &&
                segments.back().address + segments.back().data.size() == absolute) {
                segments.back().data.insert(
                    segments.back().data.end(),
                    record.begin() + 4,
                    record.begin() + 4 + count);
            } else if (count != 0) {
                HexSegment segment;
                segment.address = absolute;
                segment.data.assign(record.begin() + 4, record.begin() + 4 + count);
                segments.push_back(std::move(segment));
            }
            parsed = parsed || count != 0;
        } else if (type == 0x01) {
            eof_record = true;
            break;
        } else if (type == 0x02 && count == 2) {
            segment_address =
                (static_cast<uint32_t>(record[4]) << 8 |
                 static_cast<uint32_t>(record[5])) << 4;
        } else if (type == 0x04 && count == 2) {
            linear_address =
                (static_cast<uint32_t>(record[4]) << 8 |
                 static_cast<uint32_t>(record[5]));
        } else if (type != 0x05) {
            std::fclose(file);
            return false;
        }
    }

    std::fclose(file);
    return eof_record && parsed && !segments.empty();
}

uint32_t hex_checksum(const std::vector<HexSegment> &segments)
{
    uint32_t checksum = 0;
    for (const HexSegment &segment : segments) {
        for (uint8_t byte : segment.data) {
            checksum += byte;
        }
    }
    return checksum;
}

} // namespace rtslink
