#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace acnh_manager::agent_log {

struct ReadResult {
    bool found{false};
    std::string text{};
    std::string error{};
};

/* Startup reports end with a literal END line.  A shorter file, a killed
 * writer, or any other tail is shown as incomplete rather than successful. */
inline bool LooksComplete(std::string_view text) {
    const auto has_suffix = [text](std::string_view suffix) {
        return text.size() >= suffix.size() &&
               text.substr(text.size() - suffix.size()) == suffix;
    };
    return has_suffix("END\n") || has_suffix("END\r\n");
}

/* Split the on-console text without changing unknown future fields.  CR is
 * stripped for Windows-style lines and a final newline does not add an empty
 * display row. */
inline std::vector<std::string> SplitLines(std::string_view text) {
    std::vector<std::string> lines{};
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t end = text.find('\n', start);
        const std::size_t count =
            end == std::string_view::npos ? text.size() - start : end - start;
        std::string line(text.substr(start, count));
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return lines;
}

/* Read `/agent.log` from ACNH's Device Save through a read-only handle. */
ReadResult Read();

/* Create the empty file only when it is absent, then commit. */
bool Enable(std::string *error);

/* Delete the file, then commit.  Missing already means disabled. */
bool Disable(std::string *error);

} // namespace acnh_manager::agent_log
