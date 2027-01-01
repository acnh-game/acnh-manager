#include "save/villager_templates.hpp"

#include <zlib.h>

#include <cstring>

#ifdef __SWITCH__
#include "villager_templates_bin.h"
#endif

namespace acnh_manager::save::templates {
namespace {

constexpr std::size_t kAnimalSize = 0x13230;
constexpr std::size_t kHouseSize = 0x12E8;
constexpr std::size_t kIndexSize = 17;

std::uint16_t Read16(const std::uint8_t *data) {
    return static_cast<std::uint16_t>(data[0]) |
           static_cast<std::uint16_t>(data[1] << 8);
}

std::uint32_t Read32(const std::uint8_t *data) {
    return static_cast<std::uint32_t>(data[0]) |
           (static_cast<std::uint32_t>(data[1]) << 8) |
           (static_cast<std::uint32_t>(data[2]) << 16) |
           (static_cast<std::uint32_t>(data[3]) << 24);
}

bool Inflate(const std::uint8_t *pack, std::size_t size, std::uint32_t offset,
             std::uint16_t compressed, std::vector<std::uint8_t> *out,
             std::size_t expected, std::string *error) {
    if (offset > size || compressed > size - offset) {
        if (error != nullptr) *error = "template pack entry is truncated";
        return false;
    }
    out->assign(expected, 0);
    uLongf destination = static_cast<uLongf>(out->size());
    const int rc = uncompress(out->data(), &destination, pack + offset, compressed);
    if (rc != Z_OK || destination != expected) {
        if (error != nullptr) *error = "template pack entry did not inflate";
        return false;
    }
    return true;
}

}  // namespace

bool Decode(const std::uint8_t *pack, std::size_t size, const std::string &id,
            Pair *out, std::string *error) {
    if (pack == nullptr || out == nullptr || size < 8 ||
        pack[0] != 'A' || pack[1] != 'V' || pack[2] != 'T' || pack[3] != '1') {
        if (error != nullptr) *error = "template pack has an unknown format";
        return false;
    }
    const std::uint32_t count = Read32(pack + 4);
    if (count != 417 || count > (size - 8) / kIndexSize) {
        if (error != nullptr) *error = "template pack index is invalid";
        return false;
    }
    const std::size_t index_begin = 8;
    const std::size_t index_end = index_begin + count * kIndexSize;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t *entry = pack + index_begin + i * kIndexSize;
        if (id.size() != 5 || std::memcmp(entry, id.data(), 5) != 0) continue;
        const std::uint16_t animal_size = Read16(entry + 5);
        const std::uint16_t house_size = Read16(entry + 7);
        const std::uint32_t animal_offset = Read32(entry + 9);
        const std::uint32_t house_offset = Read32(entry + 13);
        if (animal_size == 0 || house_size == 0 ||
            animal_offset < index_end || house_offset < index_end) {
            if (error != nullptr) *error = "template pack offsets are invalid";
            return false;
        }
        return Inflate(pack, size, animal_offset, animal_size, &out->animal,
                       kAnimalSize, error) &&
               Inflate(pack, size, house_offset, house_size, &out->house,
                       kHouseSize, error);
    }
    if (error != nullptr) *error = "animal has no template";
    return false;
}

bool Ids(const std::uint8_t *pack, std::size_t size,
         std::vector<std::string> *out, std::string *error) {
    if (pack == nullptr || out == nullptr || size < 8 ||
        pack[0] != 'A' || pack[1] != 'V' || pack[2] != 'T' || pack[3] != '1') {
        if (error != nullptr) *error = "template pack has an unknown format";
        return false;
    }
    const std::uint32_t count = Read32(pack + 4);
    if (count != 417 || count > (size - 8) / kIndexSize) {
        if (error != nullptr) *error = "template pack index is invalid";
        return false;
    }
    out->clear();
    out->reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t *entry = pack + 8 + i * kIndexSize;
        out->emplace_back(reinterpret_cast<const char *>(entry), 5);
    }
    return true;
}

const std::uint8_t *Embedded(std::size_t *size) {
#ifdef __SWITCH__
    if (size != nullptr) *size = villager_templates_bin_size;
    return villager_templates_bin;
#else
    if (size != nullptr) *size = 0;
    return nullptr;
#endif
}

}  // namespace acnh_manager::save::templates
