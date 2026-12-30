#include "save/archive_rules.hpp"

#include <algorithm>
#include <cctype>
#include <vector>

namespace acnh_manager::save {
namespace {

bool EqualAsciiFold(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const unsigned char ca = static_cast<unsigned char>(a[i]);
        const unsigned char cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb)) return false;
    }
    return true;
}

bool IsDigits(std::string_view text) {
    return !text.empty() &&
           std::all_of(text.begin(), text.end(),
                       [](unsigned char c) { return std::isdigit(c) != 0; });
}

}  // namespace

bool IsAgentFile(std::string_view path) {
    /* Agent state lives only at the save root.  Keep this a closed list:
       wildcards would eventually hide a game file whose name merely starts
       with "agent". */
    static constexpr std::string_view kNames[] = {
        "agent.dat", "agent.log", "agent.tmp", "agent.bak",
    };
    for (const auto name : kNames) {
        if (EqualAsciiFold(path, name)) return true;
    }
    return false;
}

bool IsArchiveManifest(std::string_view path) {
    if (path == "manifest.json") return true;
    static constexpr std::string_view prefix = "manifest.";
    static constexpr std::string_view suffix = ".json";
    if (path.size() <= prefix.size() + suffix.size() ||
        path.substr(0, prefix.size()) != prefix ||
        path.substr(path.size() - suffix.size()) != suffix) {
        return false;
    }
    return IsDigits(path.substr(prefix.size(),
                                path.size() - prefix.size() - suffix.size()));
}

bool NormalizeArchivePath(std::string_view input, bool directory,
                          std::string *out) {
    if (out == nullptr) return false;
    out->clear();
    std::string_view path = input;
    if (directory && !path.empty() && path.back() == '/') {
        path.remove_suffix(1);
    }
    if (path.empty() || path.size() > kMaxArchivePath || path.front() == '/') {
        return false;
    }

    std::string normalized;
    normalized.reserve(path.size());
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t slash = path.find('/', start);
        const std::size_t end =
            slash == std::string_view::npos ? path.size() : slash;
        const std::string_view part = path.substr(start, end - start);
        if (part.empty() || part == "." || part == "..") return false;
        for (const unsigned char c : part) {
            if (c < 0x20 || c == 0x7f) return false;
            switch (c) {
                case '\\':
                case ':':
                case '*':
                case '?':
                case '"':
                case '<':
                case '>':
                case '|':
                    return false;
                default:
                    break;
            }
        }
        if (part.back() == ' ' || part.back() == '.') return false;
        if (!normalized.empty()) normalized.push_back('/');
        normalized.append(part.data(), part.size());
        if (slash == std::string_view::npos) break;
        start = slash + 1;
    }
    *out = std::move(normalized);
    return !out->empty();
}

}  // namespace acnh_manager::save
