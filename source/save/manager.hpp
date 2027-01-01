#pragma once

#include <switch.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace acnh_manager::save {

inline constexpr const char *kSaveRoot = "/switch/ACNH-Manager/save-backups";
inline constexpr const char *kImportRoot = "/switch/ACNH-Manager/save-imports";

struct OperationResult {
    bool ok{false};
    std::string path{};
    std::string error{};
    std::uint64_t bytes{0};
    std::uint32_t files{0};
};

struct RestorePoint {
    std::string name{};
    std::uint64_t bytes{0};
    std::string display_name{};
    std::string received_at{};
    std::int64_t received_unix{0};
    std::string received_local{};
    std::string source{};
};

bool GameRunning(std::string *error);

/* Validation only.  Nothing in the target Device Save is opened for writing. */
OperationResult ValidateArchive(FsFileSystem &sd, const std::string &path);
bool SetArchiveComment(FsFileSystem &sd, const std::string &path,
                       const std::string &comment, std::string *error);

/* Export the current ACNH Device Save as a complete stored ZIP.  The caller
   must have established that the game is not running. */
OperationResult BackupCurrent(FsFileSystem &sd, const char *directory);

std::vector<RestorePoint> ListRestorePoints(FsFileSystem &sd,
                                            std::string *error);
std::vector<RestorePoint> ListImportArchives(FsFileSystem &sd,
                                             std::string *error);
bool DeleteArchive(FsFileSystem &sd, const std::string &path,
                   std::string *error);
bool RenameArchive(FsFileSystem &sd, const std::string &path,
                   std::string_view requested_name,
                   const std::vector<RestorePoint> &archives,
                   std::size_t selected, std::string *error);

/* Validate, optionally create a timestamped restore point, then replace the
   ACNH Device Save through the official save-data filesystem.  This is the
   deliberate non-transactional JKSV-style operation: an interruption may
   leave the save incomplete and the user chooses a restore point or file. */
OperationResult ImportArchive(FsFileSystem &sd, const std::string &archive);

bool EnsureSaveDirectories(FsFileSystem &sd, std::string *error);

}  // namespace acnh_manager::save
