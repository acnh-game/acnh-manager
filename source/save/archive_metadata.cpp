#include "save/archive_metadata.hpp"

#include <algorithm>
#include <cstdio>

#include "util/time.hpp"

namespace acnh_manager::save {
namespace {

std::string JsonString(std::string_view value) {
    std::string out = "\"";
    for (const unsigned char c : value) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c < 0x20) {
            char escape[7]{};
            std::snprintf(escape, sizeof(escape), "\\u%04x", c);
            out += escape;
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    out.push_back('"');
    return out;
}

}  // namespace

std::string FormatIncomingArchiveName(std::string_view source,
                                      std::int64_t unix_seconds,
                                      std::uint32_t random_suffix) {
    std::string stamp = util::FormatUnixTimeUtc(unix_seconds);
    stamp.erase(std::remove_if(stamp.begin(), stamp.end(), [](char c) {
        return c == '-' || c == ':' || c == 'T';
    }), stamp.end());
    if (stamp.size() >= 8) stamp.insert(8, "-");
    char suffix[16]{};
    std::snprintf(suffix, sizeof(suffix), "%08x", random_suffix);
    return std::string(source) + "-" + stamp + "-" + suffix + ".zip";
}

std::string SanitizeArchiveDisplayName(std::string_view input) {
    const std::size_t slash = input.find_last_of("/\\");
    if (slash != std::string_view::npos) input.remove_prefix(slash + 1);
    std::string out;
    for (std::size_t i = 0; i < input.size();) {
        const unsigned char first = static_cast<unsigned char>(input[i]);
        if (first < 0x20 || first == 0x7f) {
            ++i;
            continue;
        }
        std::size_t bytes = 1;
        if ((first & 0xe0u) == 0xc0u) bytes = 2;
        else if ((first & 0xf0u) == 0xe0u) bytes = 3;
        else if ((first & 0xf8u) == 0xf0u) bytes = 4;
        if (i + bytes > input.size() || out.size() + bytes > 160) break;
        bool continuation = true;
        for (std::size_t j = 1; j < bytes; ++j) {
            if ((static_cast<unsigned char>(input[i + j]) & 0xc0u) != 0x80u) {
                continuation = false;
            }
        }
        if (!continuation) {
            ++i;
            continue;
        }
        out.append(input.data() + i, bytes);
        i += bytes;
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) out.pop_back();
    return out;
}

std::string IncomingArchiveComment(std::string_view original_name,
                                   std::string_view received_at,
                                   std::int64_t received_unix,
                                   std::string_view source) {
    if (original_name.empty()) return {};
    return "{\"schemaVersion\":1,\"originalName\":" + JsonString(original_name) +
           ",\"receivedAt\":" + JsonString(received_at) +
           ",\"receivedAtUnix\":" + std::to_string(received_unix) +
           ",\"source\":" + JsonString(source) + "}";
}

}  // namespace acnh_manager::save
