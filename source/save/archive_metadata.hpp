#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace acnh_manager::save {

/* Names stored on the SD card stay ASCII so every FAT implementation accepts them.
   The user-facing name and receive time travel in the ZIP comment instead. */
std::string FormatIncomingArchiveName(std::string_view source,
                                      std::int64_t unix_seconds,
                                      std::uint32_t random_suffix);
std::string SanitizeArchiveDisplayName(std::string_view input);
std::string IncomingArchiveComment(std::string_view original_name,
                                   std::string_view received_at,
                                   std::int64_t received_unix,
                                   std::string_view source);
bool NormalizeArchiveDisplayName(std::string_view input, std::string *normalized,
                                 std::string *error);
bool UpdateArchiveCommentName(std::string_view existing_comment,
                              std::string_view normalized_name,
                              std::string *updated_comment, std::string *error);

}  // namespace acnh_manager::save
