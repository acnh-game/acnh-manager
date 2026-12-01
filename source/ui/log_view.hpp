#pragma once

#include <algorithm>
#include <cstddef>

namespace acnh_manager::ui {

/* The log viewer stores a backward offset from the end.  Once the first page that fits on screen
   is visible, scrolling must stop: allowing the offset to grow to `total - 1` would leave only the
   first physical line visible, which looks like the log was erased when that line is empty. */
inline std::size_t LogMaxScroll(std::size_t total_lines, std::size_t top_page_lines) {
    if (top_page_lines >= total_lines) {
        return 0;
    }
    return total_lines - top_page_lines;
}

inline std::size_t MoveLogScroll(std::size_t current, std::size_t maximum, int direction) {
    if (direction > 0) {
        const std::size_t amount = static_cast<std::size_t>(direction);
        return current >= maximum || amount >= maximum - current
                   ? maximum
                   : current + amount;
    }
    if (direction < 0) {
        const std::size_t amount =
            static_cast<std::size_t>(-(static_cast<long long>(direction)));
        return amount >= current ? 0 : current - amount;
    }
    return current;
}

}  // namespace acnh_manager::ui
