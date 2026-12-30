#pragma once

#include <switch.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace acnh_manager::save {

/* One incoming archive being written to the staging directory.  The file stays open while
   consecutive parts arrive and is committed only at explicit batch boundaries, avoiding a full
   filesystem commit for every small RPC/HTTP chunk. */
class StagedUpload {
public:
    StagedUpload() = default;
    ~StagedUpload();
    StagedUpload(const StagedUpload &) = delete;
    StagedUpload &operator=(const StagedUpload &) = delete;

    bool Begin(FsFileSystem &fs, const std::string &path, std::string *error);
    bool Append(std::uint64_t offset, const void *data, std::size_t size,
                std::string *error);
    bool Finish(std::string *error);

    /* Called after the completed archive has been renamed to its final name. */
    void Release();
    /* Close and remove an archive that was not finalized. */
    void Discard();

    bool Active() const { return m_open; }
    std::uint64_t Offset() const { return m_offset; }
    const std::string &Path() const { return m_path; }

private:
    bool Reopen(std::string *error);

    FsFileSystem *m_fs{nullptr};
    std::string m_path{};
    FsFile m_file{};
    bool m_open{false};
    bool m_owned{false};
    std::uint64_t m_offset{0};
    std::uint64_t m_allocated{0};
    std::uint64_t m_committed{0};
};

}  // namespace acnh_manager::save
