#include "save/cbor.hpp"

#include <algorithm>
#include <cstring>

namespace acnh_manager::save {
namespace {

bool Fail(std::string *error, const char *text) {
    if (error != nullptr) *error = text;
    return false;
}

class Decoder {
public:
    Decoder(const unsigned char *data, std::size_t size) : m_data(data), m_size(size) {}

    bool Decode(Cbor *out, int depth, std::string *error) {
        if (depth > 12 || m_pos >= m_size) return Fail(error, "CBOR nesting or size is invalid");
        const unsigned char initial = m_data[m_pos++];
        const unsigned major = initial >> 5;
        const unsigned add = initial & 31u;
        if (major == 7) {
            if (add == 20) { out->type = Cbor::Type::Bool; out->boolean = false; return true; }
            if (add == 21) { out->type = Cbor::Type::Bool; out->boolean = true; return true; }
            if (add == 22) { out->type = Cbor::Type::Null; return true; }
            return Fail(error, "unsupported CBOR simple value");
        }
        std::uint64_t value = 0;
        if (!ReadLength(add, &value, error)) return false;
        switch (major) {
            case 0:
                out->type = Cbor::Type::Uint;
                out->uint = value;
                return true;
            case 2:
            case 3: {
                if (value > m_size - m_pos) return Fail(error, "CBOR string is truncated");
                const char *text = reinterpret_cast<const char *>(m_data + m_pos);
                out->type = major == 2 ? Cbor::Type::Bytes : Cbor::Type::Text;
                out->bytes.assign(text, static_cast<std::size_t>(value));
                m_pos += static_cast<std::size_t>(value);
                return true;
            }
            case 4:
            case 5: {
                if (value > 256) return Fail(error, "CBOR container is too large");
                if (major == 4) {
                    out->type = Cbor::Type::Array;
                    out->array.clear();
                    out->array.reserve(static_cast<std::size_t>(value));
                    for (std::uint64_t i = 0; i < value; ++i) {
                        Cbor item;
                        if (!Decode(&item, depth + 1, error)) return false;
                        out->array.push_back(std::move(item));
                    }
                } else {
                    out->type = Cbor::Type::Map;
                    out->map.clear();
                    out->map.reserve(static_cast<std::size_t>(value));
                    for (std::uint64_t i = 0; i < value; ++i) {
                        Cbor key;
                        if (!Decode(&key, depth + 1, error) ||
                            key.type != Cbor::Type::Text) {
                            return Fail(error, "CBOR map key is not text");
                        }
                        Cbor item;
                        if (!Decode(&item, depth + 1, error)) return false;
                        out->map.emplace_back(std::move(key.bytes), std::move(item));
                    }
                }
                return true;
            }
            default:
                return Fail(error, "unsupported CBOR type");
        }
    }

    bool Done() const { return m_pos == m_size; }

private:
    bool ReadLength(unsigned add, std::uint64_t *out, std::string *error) {
        if (add < 24) {
            *out = add;
            return true;
        }
        const unsigned bytes = add == 24 ? 1 : add == 25 ? 2 : add == 26 ? 4 :
                               add == 27 ? 8 : 0;
        if (bytes == 0 || m_size - m_pos < bytes) {
            return Fail(error, "CBOR length is invalid");
        }
        std::uint64_t value = 0;
        for (unsigned i = 0; i < bytes; ++i) value = (value << 8) | m_data[m_pos++];
        *out = value;
        return true;
    }

    const unsigned char *m_data;
    std::size_t m_size;
    std::size_t m_pos{0};
};

void PutLength(std::string *out, unsigned major, std::uint64_t value) {
    if (value < 24) {
        out->push_back(static_cast<char>((major << 5) | value));
    } else if (value <= 0xff) {
        out->push_back(static_cast<char>((major << 5) | 24));
        out->push_back(static_cast<char>(value));
    } else if (value <= 0xffff) {
        out->push_back(static_cast<char>((major << 5) | 25));
        out->push_back(static_cast<char>(value >> 8));
        out->push_back(static_cast<char>(value));
    } else if (value <= 0xffffffffull) {
        out->push_back(static_cast<char>((major << 5) | 26));
        for (int shift = 24; shift >= 0; shift -= 8)
            out->push_back(static_cast<char>(value >> shift));
    } else {
        out->push_back(static_cast<char>((major << 5) | 27));
        for (int shift = 56; shift >= 0; shift -= 8)
            out->push_back(static_cast<char>(value >> shift));
    }
}

void Encode(const Cbor &value, std::string *out) {
    switch (value.type) {
        case Cbor::Type::Null: out->push_back(static_cast<char>(0xf6)); break;
        case Cbor::Type::Bool:
            out->push_back(static_cast<char>(value.boolean ? 0xf5 : 0xf4));
            break;
        case Cbor::Type::Uint: PutLength(out, 0, value.uint); break;
        case Cbor::Type::Bytes:
            PutLength(out, 2, value.bytes.size());
            out->append(value.bytes);
            break;
        case Cbor::Type::Text:
            PutLength(out, 3, value.bytes.size());
            out->append(value.bytes);
            break;
        case Cbor::Type::Array:
            PutLength(out, 4, value.array.size());
            for (const auto &item : value.array) Encode(item, out);
            break;
        case Cbor::Type::Map: {
            std::vector<const std::pair<std::string, Cbor> *> sorted;
            for (const auto &item : value.map) sorted.push_back(&item);
            std::sort(sorted.begin(), sorted.end(),
                      [](const auto *a, const auto *b) { return a->first < b->first; });
            PutLength(out, 5, sorted.size());
            for (const auto *item : sorted) {
                PutLength(out, 3, item->first.size());
                out->append(item->first);
                Encode(item->second, out);
            }
            break;
        }
    }
}

}  // namespace

Cbor Cbor::Bool(bool value) {
    Cbor out;
    out.type = Type::Bool;
    out.boolean = value;
    return out;
}
Cbor Cbor::Uint(std::uint64_t value) {
    Cbor out;
    out.type = Type::Uint;
    out.uint = value;
    return out;
}
Cbor Cbor::Bytes(std::string value) {
    Cbor out;
    out.type = Type::Bytes;
    out.bytes = std::move(value);
    return out;
}
Cbor Cbor::Text(std::string value) {
    Cbor out;
    out.type = Type::Text;
    out.bytes = std::move(value);
    return out;
}
Cbor Cbor::Array(std::vector<Cbor> value) {
    Cbor out;
    out.type = Type::Array;
    out.array = std::move(value);
    return out;
}
Cbor Cbor::Map(std::vector<std::pair<std::string, Cbor>> value) {
    Cbor out;
    out.type = Type::Map;
    out.map = std::move(value);
    return out;
}
const Cbor *Cbor::Find(const std::string &key) const {
    if (type != Type::Map) return nullptr;
    for (const auto &item : map) if (item.first == key) return &item.second;
    return nullptr;
}

bool DecodeCbor(const unsigned char *data, std::size_t size, Cbor *out,
                std::string *error) {
    if (data == nullptr || out == nullptr) return Fail(error, "CBOR input is missing");
    Decoder decoder(data, size);
    if (!decoder.Decode(out, 0, error)) return false;
    return decoder.Done() || Fail(error, "CBOR has trailing bytes");
}

std::string EncodeCbor(const Cbor &value) {
    std::string out;
    Encode(value, &out);
    return out;
}

}  // namespace acnh_manager::save
