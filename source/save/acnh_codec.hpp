#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace acnh_manager::save::acnh {

struct MainPair {
    std::vector<std::uint8_t> header;
    std::vector<std::uint8_t> data;
};

bool DecryptMain(MainPair *pair, std::string *error);
bool UpdateMainHashes(std::vector<std::uint8_t> *data, std::string *error);
bool EncryptMain(MainPair *pair, std::uint32_t seed, std::string *error);

std::uint32_t Murmur3(const std::uint8_t *data, std::size_t size,
                      std::uint32_t seed = 0);
void Aes128Block(const std::uint8_t *key, const std::uint8_t *input,
                 std::uint8_t *output);

}  // namespace acnh_manager::save::acnh
