#include "save/staged_upload.hpp"

#include <cstdio>

#include "util/fs_path.hpp"

namespace acnh_manager::save {
namespace {

constexpr std::uint64_t kCommitBatch = 4ull * 1024ull * 1024ull;

std::string RcText(const char *what, Result rc) {
    char text[128]{};
    std::snprintf(text, sizeof(text), "%s rc=0x%08X", what,
                  static_cast<unsigned>(rc));
    return text;
}

bool Fail(std::string *error, const char *what, Result rc) {
    if (error != nullptr) *error = RcText(what, rc);
    return false;
}

bool Fail(std::string *error, const char *text) {
    if (error != nullptr) *error = text;
    return false;
}

}  // namespace

StagedUpload::~StagedUpload() {
    Discard();
}

bool StagedUpload::Begin(FsFileSystem &fs, const std::string &path,
                         std::string *error) {
    Discard();
    const util::FsPath file_path(path);
    Result rc = fsFsCreateFile(&fs, file_path.c_str(), 0, 0);
    if (R_FAILED(rc)) return Fail(error, "create upload staging file", rc);
    m_fs = &fs;
    m_path = path;
    m_owned = true;
    m_offset = 0;
    m_allocated = 0;
    m_committed = 0;
    if (!Reopen(error)) {
        Discard();
        return false;
    }
    return true;
}

bool StagedUpload::Append(std::uint64_t offset, const void *data,
                          std::size_t size, std::string *error) {
    if (!m_open || offset != m_offset || data == nullptr || size == 0) {
        return Fail(error, "upload staging file is not ready for this offset");
    }
    const std::uint64_t end = offset + static_cast<std::uint64_t>(size);
    if (end < offset) return Fail(error, "upload offset overflow");
    if (end > m_allocated) {
        /* Reserve in the same 4 MiB units used for commits so SetSize is infrequent too. */
        const std::uint64_t grown =
            ((end + kCommitBatch - 1) / kCommitBatch) * kCommitBatch;
        Result rc = fsFileSetSize(&m_file, static_cast<s64>(grown));
        if (R_FAILED(rc)) return Fail(error, "size upload staging file", rc);
        m_allocated = grown;
    }
    Result rc = fsFileWrite(&m_file, static_cast<s64>(offset), data, size,
                            FsWriteOption_None);
    if (R_FAILED(rc)) return Fail(error, "write upload staging file", rc);
    m_offset = end;
    if (m_offset - m_committed >= kCommitBatch) {
        fsFileClose(&m_file);
        m_open = false;
        rc = fsFsCommit(m_fs);
        if (R_FAILED(rc)) return Fail(error, "commit upload staging file", rc);
        m_committed = m_offset;
        if (!Reopen(error)) return false;
    }
    return true;
}

bool StagedUpload::Finish(std::string *error) {
    if (!m_open) return Fail(error, "upload staging file is not open");
    if (m_allocated != m_offset) {
        Result rc = fsFileSetSize(&m_file, static_cast<s64>(m_offset));
        if (R_FAILED(rc)) return Fail(error, "trim upload staging file", rc);
        m_allocated = m_offset;
    }
    Result rc = fsFileFlush(&m_file);
    fsFileClose(&m_file);
    m_open = false;
    if (R_FAILED(rc)) return Fail(error, "flush upload staging file", rc);
    rc = fsFsCommit(m_fs);
    if (R_FAILED(rc)) return Fail(error, "commit finished upload staging file", rc);
    m_committed = m_offset;
    return true;
}

void StagedUpload::Release() {
    if (m_open) fsFileClose(&m_file);
    m_open = false;
    m_owned = false;
    m_fs = nullptr;
    m_path.clear();
    m_offset = 0;
    m_allocated = 0;
    m_committed = 0;
}

void StagedUpload::Discard() {
    if (m_open) fsFileClose(&m_file);
    m_open = false;
    if (m_owned && m_fs != nullptr && !m_path.empty()) {
        const util::FsPath path(m_path);
        (void)fsFsDeleteFile(m_fs, path.c_str());
        (void)fsFsCommit(m_fs);
    }
    m_owned = false;
    m_fs = nullptr;
    m_path.clear();
    m_offset = 0;
    m_allocated = 0;
    m_committed = 0;
}

bool StagedUpload::Reopen(std::string *error) {
    const util::FsPath path(m_path);
    Result rc = fsFsOpenFile(m_fs, path.c_str(), FsOpenMode_Read | FsOpenMode_Write,
                             &m_file);
    if (R_FAILED(rc)) return Fail(error, "open upload staging file", rc);
    m_open = true;
    return true;
}

}  // namespace acnh_manager::save
