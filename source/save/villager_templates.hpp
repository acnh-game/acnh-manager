#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace acnh_manager::save::templates {

struct Pair {
    std::vector<std::uint8_t> animal;
    std::vector<std::uint8_t> house;
};

bool Decode(const std::uint8_t *pack, std::size_t size, const std::string &id,
            Pair *out, std::string *error);
bool Ids(const std::uint8_t *pack, std::size_t size,
         std::vector<std::string> *out, std::string *error);

/* Null outside the device build, where the compressed bank is linked through bin2s. */
const std::uint8_t *Embedded(std::size_t *size);

}  // namespace acnh_manager::save::templates
