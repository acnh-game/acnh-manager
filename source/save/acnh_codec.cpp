#include "save/acnh_codec.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace acnh_manager::save::acnh {
namespace {

constexpr std::size_t kHeaderSize = 0x300;
constexpr std::size_t kMainSize = 0x9B0E90;

struct HashRegion {
    std::size_t hash_offset;
    std::size_t length;
};

constexpr std::array<HashRegion, 19> kRev34MainHashes{{
    {0x000110, 0x1E339C}, {0x1E34B0, 0x3D089C},
    {0x5B3E60, 0x037ACC}, {0x5EB930, 0x03CE5C},
    {0x6288A0, 0x037ACC}, {0x660370, 0x03CE5C},
    {0x69D2E0, 0x037ACC}, {0x6D4DB0, 0x03CE5C},
    {0x711D20, 0x037ACC}, {0x7497F0, 0x03CE5C},
    {0x786760, 0x037ACC}, {0x7BE230, 0x03CE5C},
    {0x7FB1A0, 0x037ACC}, {0x832C70, 0x03CE5C},
    {0x86FBE0, 0x037ACC}, {0x8A76B0, 0x03CE5C},
    {0x8E4620, 0x037ACC}, {0x91C0F0, 0x03CE5C},
    {0x958F50, 0x057F3C},
}};

std::uint32_t Read32(const std::uint8_t *data) {
    return static_cast<std::uint32_t>(data[0]) |
           (static_cast<std::uint32_t>(data[1]) << 8) |
           (static_cast<std::uint32_t>(data[2]) << 16) |
           (static_cast<std::uint32_t>(data[3]) << 24);
}

void Write32(std::uint8_t *data, std::uint32_t value) {
    data[0] = static_cast<std::uint8_t>(value);
    data[1] = static_cast<std::uint8_t>(value >> 8);
    data[2] = static_cast<std::uint8_t>(value >> 16);
    data[3] = static_cast<std::uint8_t>(value >> 24);
}

class XorShift128 {
public:
    explicit XorShift128(std::uint32_t seed)
        : m_a(kMersenne * (seed ^ (seed >> 30)) + 1),
          m_b(kMersenne * (m_a ^ (m_a >> 30)) + 2),
          m_c(kMersenne * (m_b ^ (m_b >> 30)) + 3),
          m_d(kMersenne * (m_c ^ (m_c >> 30)) + 4) {}

    std::uint32_t Next() {
        std::uint32_t value = m_a;
        m_a = m_b;
        m_b = m_c;
        m_c = m_d;
        value ^= value << 11;
        value ^= value >> 8;
        return m_d = value ^ m_d ^ (m_d >> 19);
    }

    std::uint64_t Next64() {
        return (static_cast<std::uint64_t>(Next()) << 32) | Next();
    }

private:
    static constexpr std::uint32_t kMersenne = 0x6C078965u;
    std::uint32_t m_a, m_b, m_c, m_d;
};

std::uint8_t GfMultiply(std::uint8_t a, std::uint8_t b) {
    std::uint8_t value = 0;
    while (b != 0) {
        if ((b & 1) != 0) value ^= a;
        const bool high = (a & 0x80) != 0;
        a = static_cast<std::uint8_t>(a << 1);
        if (high) a ^= 0x1B;
        b >>= 1;
    }
    return value;
}

std::uint8_t GfPower(std::uint8_t value, unsigned power) {
    std::uint8_t result = 1;
    while (power != 0) {
        if ((power & 1u) != 0) result = GfMultiply(result, value);
        value = GfMultiply(value, value);
        power >>= 1;
    }
    return result;
}

std::uint8_t RotateLeft8(std::uint8_t value, unsigned shift) {
    return static_cast<std::uint8_t>((value << shift) | (value >> (8 - shift)));
}

const std::array<std::uint8_t, 256> &SBox() {
    static const std::array<std::uint8_t, 256> table = [] {
        std::array<std::uint8_t, 256> out{};
        for (unsigned value = 0; value < 256; ++value) {
            const std::uint8_t inverse =
                value == 0 ? 0 : GfPower(static_cast<std::uint8_t>(value), 254);
            out[value] = static_cast<std::uint8_t>(
                inverse ^ RotateLeft8(inverse, 1) ^ RotateLeft8(inverse, 2) ^
                RotateLeft8(inverse, 3) ^ RotateLeft8(inverse, 4) ^ 0x63);
        }
        return out;
    }();
    return table;
}

struct Aes128 {
    std::array<std::uint8_t, 176> round_keys{};

    explicit Aes128(const std::uint8_t *key) {
        std::memcpy(round_keys.data(), key, 16);
        std::uint8_t rcon = 1;
        std::size_t generated = 16;
        std::array<std::uint8_t, 4> temp{};
        while (generated < round_keys.size()) {
            std::memcpy(temp.data(), round_keys.data() + generated - 4, 4);
            if ((generated % 16) == 0) {
                const std::uint8_t first = temp[0];
                temp[0] = SBox()[temp[1]] ^ rcon;
                temp[1] = SBox()[temp[2]];
                temp[2] = SBox()[temp[3]];
                temp[3] = SBox()[first];
                rcon = GfMultiply(rcon, 2);
            }
            for (std::size_t i = 0; i < 4; ++i) {
                round_keys[generated] =
                    static_cast<std::uint8_t>(round_keys[generated - 16] ^ temp[i]);
                ++generated;
            }
        }
    }

    void Encrypt(const std::uint8_t *input, std::uint8_t *output) const {
        std::array<std::uint8_t, 16> state{};
        for (std::size_t i = 0; i < 16; ++i)
            state[i] = static_cast<std::uint8_t>(input[i] ^ round_keys[i]);

        for (std::size_t round = 1; round <= 10; ++round) {
            for (std::uint8_t &byte : state) byte = SBox()[byte];
            // AES state is column-major. Row shifts are 0,1,2,3.
            const std::array<std::uint8_t, 16> shifted = state;
            for (std::size_t row = 1; row < 4; ++row) {
                for (std::size_t column = 0; column < 4; ++column) {
                    state[row + 4 * column] =
                        shifted[row + 4 * ((column + row) % 4)];
                }
            }
            if (round != 10) {
                for (std::size_t column = 0; column < 4; ++column) {
                    std::uint8_t *c = state.data() + column * 4;
                    const std::uint8_t a0 = c[0], a1 = c[1], a2 = c[2], a3 = c[3];
                    c[0] = static_cast<std::uint8_t>(
                        GfMultiply(a0, 2) ^ GfMultiply(a1, 3) ^ a2 ^ a3);
                    c[1] = static_cast<std::uint8_t>(
                        a0 ^ GfMultiply(a1, 2) ^ GfMultiply(a2, 3) ^ a3);
                    c[2] = static_cast<std::uint8_t>(
                        a0 ^ a1 ^ GfMultiply(a2, 2) ^ GfMultiply(a3, 3));
                    c[3] = static_cast<std::uint8_t>(
                        GfMultiply(a0, 3) ^ a1 ^ a2 ^ GfMultiply(a3, 2));
                }
            }
            for (std::size_t i = 0; i < 16; ++i)
                state[i] ^= round_keys[round * 16 + i];
        }
        std::memcpy(output, state.data(), state.size());
    }
};

void IncrementCounter(std::array<std::uint8_t, 16> *counter) {
    for (std::size_t i = counter->size(); i-- > 0;) {
        if (++(*counter)[i] != 0) break;
    }
}

void AesCtr(std::vector<std::uint8_t> *data, const std::uint8_t *key,
            const std::uint8_t *initial_counter) {
    Aes128 aes(key);
    std::array<std::uint8_t, 16> counter{};
    std::memcpy(counter.data(), initial_counter, counter.size());
    std::array<std::uint8_t, 16> stream{};
    for (std::size_t offset = 0; offset < data->size(); offset += 16) {
        aes.Encrypt(counter.data(), stream.data());
        const std::size_t count = std::min<std::size_t>(16, data->size() - offset);
        for (std::size_t i = 0; i < count; ++i) (*data)[offset + i] ^= stream[i];
        IncrementCounter(&counter);
    }
}

void GetParam(const std::uint32_t *words, std::size_t index,
              std::uint8_t *result) {
    XorShift128 random(words[words[index] & 0x7F]);
    const unsigned params = words[words[index + 1] & 0x7F] & 0x7F;
    const unsigned rolls = (params & 0xF) + 1;
    for (unsigned i = 0; i < rolls; ++i) (void)random.Next64();
    for (std::size_t i = 0; i < 16; ++i)
        result[i] = static_cast<std::uint8_t>(random.Next() >> 24);
}

void KeyAndCounter(const std::uint8_t *header, std::uint8_t *key,
                   std::uint8_t *counter) {
    std::array<std::uint32_t, 128> words{};
    for (std::size_t i = 0; i < words.size(); ++i)
        words[i] = Read32(header + 0x100 + i * 4);
    GetParam(words.data(), 0, key);
    GetParam(words.data(), 2, counter);
}

}  // namespace

std::uint32_t Murmur3(const std::uint8_t *data, std::size_t size,
                      std::uint32_t seed) {
    std::uint32_t checksum = seed;
    for (std::size_t offset = 0; offset < size; offset += 4) {
        std::uint32_t value = Read32(data + offset);
        value = (value * 0x16A88000u) | ((value * 0xCC9E2D51u) >> 17);
        value *= 0x1B873593u;
        checksum ^= value;
        checksum = (checksum >> 19) | (checksum << 13);
        checksum = checksum * 5u + 0xE6546B64u;
    }
    checksum ^= static_cast<std::uint32_t>(size);
    checksum ^= checksum >> 16;
    checksum *= 0x85EBCA6Bu;
    checksum ^= checksum >> 13;
    checksum *= 0xC2B2AE35u;
    checksum ^= checksum >> 16;
    return checksum;
}

void Aes128Block(const std::uint8_t *key, const std::uint8_t *input,
                 std::uint8_t *output) {
    Aes128(key).Encrypt(input, output);
}

bool DecryptMain(MainPair *pair, std::string *error) {
    if (pair == nullptr || pair->header.size() < kHeaderSize) {
        if (error != nullptr) *error = "mainHeader.dat is truncated";
        return false;
    }
    if (pair->data.size() != kMainSize) {
        if (error != nullptr) *error = "main.dat is not revision 34";
        return false;
    }
    if (Read32(pair->header.data()) != 0x000A0002u ||
        Read32(pair->header.data() + 4) != 0x000A0028u ||
        (static_cast<std::uint16_t>(pair->header[0x0E]) |
         static_cast<std::uint16_t>(pair->header[0x0F] << 8)) != 34) {
        if (error != nullptr) *error = "save is not revision 34";
        return false;
    }
    std::uint8_t key[16]{};
    std::uint8_t counter[16]{};
    KeyAndCounter(pair->header.data(), key, counter);
    AesCtr(&pair->data, key, counter);
    return true;
}

bool UpdateMainHashes(std::vector<std::uint8_t> *data, std::string *error) {
    if (data == nullptr || data->size() != kMainSize) {
        if (error != nullptr) *error = "main.dat is not revision 34";
        return false;
    }
    for (const HashRegion &region : kRev34MainHashes) {
        const std::size_t begin = region.hash_offset + 4;
        if (begin + region.length > data->size()) {
            if (error != nullptr) *error = "revision 34 hash region exceeds main.dat";
            return false;
        }
        Write32(data->data() + region.hash_offset,
                Murmur3(data->data() + begin, region.length));
    }
    return true;
}

bool EncryptMain(MainPair *pair, std::uint32_t seed, std::string *error) {
    if (pair == nullptr || pair->header.size() < 0x100) {
        if (error != nullptr) *error = "mainHeader.dat has no version block";
        return false;
    }
    std::array<std::uint8_t, kHeaderSize> next_header{};
    std::memcpy(next_header.data(), pair->header.data(), 0x100);
    XorShift128 random(seed);
    for (std::size_t i = 0; i < 128; ++i)
        Write32(next_header.data() + 0x100 + i * 4, random.Next());
    std::uint8_t key[16]{};
    std::uint8_t counter[16]{};
    KeyAndCounter(next_header.data(), key, counter);
    AesCtr(&pair->data, key, counter);
    pair->header.assign(next_header.begin(), next_header.end());
    return true;
}

}  // namespace acnh_manager::save::acnh
