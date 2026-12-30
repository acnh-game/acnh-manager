#pragma once

#include <cstdint>
#include <string>

namespace acnh_manager::util {

/* Format a UTC Unix timestamp using the console's configured time zone.
   Callers fall back to UTC if time:u is unavailable. */
std::string FormatUnixTimeLocal(std::int64_t unix_seconds);

}  // namespace acnh_manager::util
