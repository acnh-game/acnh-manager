#include "save/archive_metadata.hpp"

#include <algorithm>
#include <cstdio>
#include <vector>

#include "util/json.hpp"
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

bool NormalizeArchiveDisplayName(std::string_view input, std::string *normalized,
                                 std::string *error) {
    struct CodePoint {
        std::size_t begin;
        std::size_t end;
        std::uint32_t value;
    };
    std::vector<CodePoint> points;
    for (std::size_t pos = 0; pos < input.size();) {
        const unsigned char first = static_cast<unsigned char>(input[pos]);
        std::size_t length = 0;
        std::uint32_t value = 0;
        if (first < 0x80) {
            length = 1;
            value = first;
        } else if ((first & 0xe0u) == 0xc0u) {
            length = 2;
            value = first & 0x1fu;
        } else if ((first & 0xf0u) == 0xe0u) {
            length = 3;
            value = first & 0x0fu;
        } else if ((first & 0xf8u) == 0xf0u) {
            length = 4;
            value = first & 0x07u;
        } else {
            if (error != nullptr) *error = "name contains invalid UTF-8";
            return false;
        }
        if (pos + length > input.size()) {
            if (error != nullptr) *error = "name contains incomplete UTF-8";
            return false;
        }
        for (std::size_t i = 1; i < length; ++i) {
            const unsigned char next =
                static_cast<unsigned char>(input[pos + i]);
            if ((next & 0xc0u) != 0x80u) {
                if (error != nullptr) *error = "name contains invalid UTF-8";
                return false;
            }
            value = (value << 6) | (next & 0x3fu);
        }
        const std::uint32_t minimum =
            length == 1 ? 0u : length == 2 ? 0x80u : length == 3 ? 0x800u
                                                               : 0x10000u;
        if (value < minimum || value > 0x10ffffu ||
            (value >= 0xd800u && value <= 0xdfffu)) {
            if (error != nullptr) *error = "name contains invalid UTF-8";
            return false;
        }
        points.push_back({pos, pos + length, value});
        pos += length;
    }
    const auto whitespace = [](std::uint32_t value) {
        return value == 0x20 || value == 0x09 || value == 0x0a ||
               value == 0x0d || value == 0xa0 || value == 0x1680 ||
               (value >= 0x2000 && value <= 0x200a) || value == 0x2028 ||
               value == 0x2029 || value == 0x202f || value == 0x205f ||
               value == 0x3000 || value == 0xfeff;
    };
    std::size_t first = 0;
    std::size_t last = points.size();
    while (first < last && whitespace(points[first].value)) ++first;
    while (last > first && whitespace(points[last - 1].value)) --last;
    for (std::size_t i = first; i < last; ++i) {
        const std::uint32_t value = points[i].value;
        if (value < 0x20 || value == 0x7f ||
            (value >= 0x80 && value <= 0x9f)) {
            if (error != nullptr) *error = "name contains a control character";
            return false;
        }
    }
    if (last - first > 150) {
        if (error != nullptr) *error = "name exceeds 150 characters";
        return false;
    }
    normalized->clear();
    if (first < last) {
        normalized->assign(input.data() + points[first].begin,
                           points[last - 1].end - points[first].begin);
    }
    return true;
}

bool UpdateArchiveCommentName(std::string_view existing_comment,
                              std::string_view normalized_name,
                              std::string *updated_comment, std::string *error) {
    json::Value root;
    if (existing_comment.empty()) {
        root.type = json::Type::Object;
        root.object.emplace_back("schemaVersion", json::Value::MakeNumber(1));
    } else {
        std::string parse_error;
        if (!json::Parse(existing_comment, &root, &parse_error) ||
            !root.IsObject()) {
            if (error != nullptr) *error = "existing archive metadata is invalid";
            return false;
        }
    }
    root.object.erase(
        std::remove_if(root.object.begin(), root.object.end(),
                       [](const auto &entry) { return entry.first == "originalName"; }),
        root.object.end());
    if (!normalized_name.empty()) {
        root.object.emplace_back("originalName",
            json::Value::MakeString(std::string(normalized_name)));
    }
    *updated_comment = json::Dump(root);
    if (updated_comment->size() > 65535) {
        if (error != nullptr) *error = "archive metadata is too large";
        return false;
    }
    return true;
}

}  // namespace acnh_manager::save
