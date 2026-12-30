#include "util/local_time.hpp"

#include <switch.h>

#include <cstdio>

#include "util/time.hpp"

namespace acnh_manager::util {

std::string FormatUnixTimeLocal(std::int64_t unix_seconds) {
    if (unix_seconds >= 0) {
        TimeCalendarTime local{};
        if (R_SUCCEEDED(timeToCalendarTimeWithMyRule(
                static_cast<u64>(unix_seconds), &local, nullptr))) {
            char text[32]{};
            std::snprintf(text, sizeof(text), "%04u-%02u-%02u %02u:%02u",
                          static_cast<unsigned>(local.year),
                          static_cast<unsigned>(local.month),
                          static_cast<unsigned>(local.day),
                          static_cast<unsigned>(local.hour),
                          static_cast<unsigned>(local.minute));
            return text;
        }
    }
    const std::string utc = FormatUnixTimeUtc(unix_seconds);
    return utc.size() >= 16 ? utc.substr(0, 10) + " " + utc.substr(11, 5) : utc;
}

}  // namespace acnh_manager::util
