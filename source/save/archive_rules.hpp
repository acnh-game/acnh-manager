#pragma once

/* Rules shared by Manager's exports and imports.  They deliberately know
   nothing about libnx so the host tests can pin which archive members belong
   to the game and which sidecars must survive an offline restore. */

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace acnh_manager::save {

/* Longest relative path accepted from a save archive.  The save filesystem
   accepts much longer paths, but these bounds keep a hostile central
   directory from turning into unbounded allocations. */
inline constexpr std::size_t kMaxArchivePath = 1024;
inline constexpr std::size_t kMaxArchiveEntries = 512;
inline constexpr std::uint64_t kMaxArchiveBytes = 100ull * 1024ull * 1024ull;

bool IsAgentFile(std::string_view path);
bool IsArchiveManifest(std::string_view path);
bool NormalizeArchivePath(std::string_view input, bool directory,
                          std::string *out);

}  // namespace acnh_manager::save
