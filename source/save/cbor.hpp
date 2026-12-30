#pragma once

/* Minimal canonical CBOR value used by the Manager RPC endpoint and the
   persistent Agent credential reader.  It implements only the types those
   two interfaces carry; unknown tags and indefinite lengths fail closed. */

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace acnh_manager::save {

struct Cbor {
    enum class Type { Null, Bool, Uint, Bytes, Text, Array, Map };
    Type type{Type::Null};
    bool boolean{false};
    std::uint64_t uint{0};
    std::string bytes{};
    std::vector<Cbor> array{};
    std::vector<std::pair<std::string, Cbor>> map{};

    static Cbor Bool(bool value);
    static Cbor Uint(std::uint64_t value);
    static Cbor Bytes(std::string value);
    static Cbor Text(std::string value);
    static Cbor Array(std::vector<Cbor> value);
    static Cbor Map(std::vector<std::pair<std::string, Cbor>> value);
    const Cbor *Find(const std::string &key) const;
};

bool DecodeCbor(const unsigned char *data, std::size_t size, Cbor *out,
                std::string *error);
std::string EncodeCbor(const Cbor &value);

}  // namespace acnh_manager::save
