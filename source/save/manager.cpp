#include "save/manager.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <string_view>
#include <utility>

#include <zlib.h>

#include "env/detect.hpp"
#include "save/archive_metadata.hpp"
#include "save/archive_rules.hpp"
#include "save/zip_reader.hpp"
#include "util/fs_path.hpp"
#include "util/json.hpp"
#include "util/local_time.hpp"
#include "util/time.hpp"

namespace acnh_manager::save {
namespace {

constexpr u64 kAcnhTitleId = 0x01006F8002326000ull;
constexpr std::size_t kIoBuffer = 64 * 1024;
constexpr std::size_t kCommitWindow = 4 * 1024 * 1024;
constexpr std::uint32_t kLocalSig = 0x04034b50u;
constexpr std::uint32_t kCentralSig = 0x02014b50u;
constexpr std::uint32_t kEndSig = 0x06054b50u;
constexpr std::uint32_t kDescriptorSig = 0x08074b50u;

std::string RcText(const char *what, Result rc) {
    char text[128]{};
    std::snprintf(text, sizeof(text), "%s rc=0x%08X", what,
                  static_cast<unsigned>(rc));
    return text;
}

void Put16(std::vector<unsigned char> &out, std::uint16_t value) {
    out.push_back(static_cast<unsigned char>(value));
    out.push_back(static_cast<unsigned char>(value >> 8));
}

void Put32(std::vector<unsigned char> &out, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<unsigned char>(value >> shift));
    }
}

FsSaveDataAttribute AcnhAttribute() {
    FsSaveDataAttribute attr{};
    attr.application_id = kAcnhTitleId;
    attr.save_data_type = FsSaveDataType_Device;
    return attr;
}

bool WriteAt(FsFile &file, std::uint64_t offset, const void *data,
             std::size_t size, std::string *error) {
    const auto *bytes = static_cast<const unsigned char *>(data);
    const Result grow =
        fsFileSetSize(&file, static_cast<s64>(offset + size));
    if (R_FAILED(grow)) {
        if (error != nullptr) *error = RcText("size file", grow);
        return false;
    }
    const Result rc =
        fsFileWrite(&file, static_cast<s64>(offset), bytes,
                    static_cast<u64>(size), FsWriteOption_Flush);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = RcText("write file", rc);
        return false;
    }
    return true;
}

bool ReadAt(FsFile &file, std::uint64_t offset, void *data, std::size_t size) {
    auto *bytes = static_cast<unsigned char *>(data);
    std::size_t done = 0;
    while (done < size) {
        u64 got = 0;
        const Result rc = fsFileRead(
            &file, static_cast<s64>(offset + done), bytes + done,
            static_cast<u64>(size - done), FsReadOption_None, &got);
        if (R_FAILED(rc) || got == 0 || got > size - done) return false;
        done += static_cast<std::size_t>(got);
    }
    return true;
}

class NamedFileReader final : public RandomReader {
public:
    NamedFileReader(FsFileSystem &fs, const std::string &name)
        : m_fs(fs), m_name(name) {}
    ~NamedFileReader() override {
        if (m_open) fsFileClose(&m_file);
    }

    bool Open(std::string *error) {
        const util::FsPath path(m_name);
        const Result rc = fsFsOpenFile(&m_fs, path.c_str(), FsOpenMode_Read,
                                       &m_file);
        if (R_FAILED(rc)) {
            if (error != nullptr) *error = RcText("open archive", rc);
            return false;
        }
        s64 size = 0;
        const Result size_rc = fsFileGetSize(&m_file, &size);
        if (R_FAILED(size_rc) || size < 0) {
            if (error != nullptr) *error = RcText("read archive size", R_FAILED(size_rc) ? size_rc : 0xD401);
            fsFileClose(&m_file);
            return false;
        }
        m_size = static_cast<std::uint64_t>(size);
        m_open = true;
        return true;
    }

    std::uint64_t Size() const override { return m_size; }
    bool ReadAt(std::uint64_t offset, void *out, std::size_t size) override {
        return offset <= m_size && size <= m_size - offset &&
               acnh_manager::save::ReadAt(m_file, offset, out, size);
    }

private:
    FsFileSystem &m_fs;
    std::string m_name;
    FsFile m_file{};
    std::uint64_t m_size{0};
    bool m_open{false};
};

struct ZipRecord {
    std::string path;
    std::uint32_t crc{0};
    std::uint32_t size{0};
    std::uint32_t local_offset{0};
};

struct BackupNode {
    std::string path;
    bool directory{false};
    std::uint64_t size{0};
};

bool EnsureRelativeDirectories(FsFileSystem &fs, const std::string &path,
                               std::string *error) {
    std::size_t slash = 0;
    while ((slash = path.find('/', slash)) != std::string::npos) {
        std::string parent = path.substr(0, slash);
        if (parent.empty() || parent.front() != '/') parent.insert(parent.begin(), '/');
        const util::FsPath arg(parent);
        const Result rc = fsFsCreateDirectory(&fs, arg.c_str());
        if (R_FAILED(rc) && rc != 0x00000402) {
            if (error != nullptr) *error = RcText("create directory", rc);
            return false;
        }
        ++slash;
    }
    return true;
}

bool CollectNodes(FsFileSystem &save, const std::string &directory,
                  const std::string &relative, bool root,
                  std::vector<BackupNode> *nodes, std::uint64_t *total,
                  std::string *error) {
    const util::FsPath dir(directory.empty() ? "/" : directory);
    FsDir handle{};
    Result rc = fsFsOpenDirectory(
        &save, dir.c_str(), FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles,
        &handle);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = RcText("open save directory", rc);
        return false;
    }
    std::array<FsDirectoryEntry, 16> entries{};
    while (true) {
        s64 count = 0;
        rc = fsDirRead(&handle, &count, entries.size(), entries.data());
        if (R_FAILED(rc)) {
            fsDirClose(&handle);
            if (error != nullptr) *error = RcText("read save directory", rc);
            return false;
        }
        if (count == 0) break;
        const std::size_t n = std::min(
            static_cast<std::size_t>(count), entries.size());
        for (std::size_t i = 0; i < n; ++i) {
            const std::string name(entries[i].name);
            if (root && IsAgentFile(name)) continue;
            const std::string path = relative.empty() ? name
                                                      : relative + "/" + name;
            const std::string full = directory.empty() ? "/" + name
                                                       : directory + "/" + name;
            if (entries[i].type == FsDirEntryType_Dir) {
                nodes->push_back({path, true, 0});
                if (!CollectNodes(save, full, path, false, nodes, total,
                                  error)) {
                    fsDirClose(&handle);
                    return false;
                }
            } else if (entries[i].type == FsDirEntryType_File) {
                if (nodes->size() >= kMaxArchiveEntries - 1) {
                    fsDirClose(&handle);
                    if (error != nullptr) *error = "save contains too many files for an archive";
                    return false;
                }
                nodes->push_back({path, false,
                                  static_cast<std::uint64_t>(entries[i].file_size)});
                *total += entries[i].file_size;
                if (*total > kMaxArchiveBytes - 1024 * 1024) {
                    fsDirClose(&handle);
                    if (error != nullptr) *error = "save is larger than 100 MiB";
                    return false;
                }
            }
        }
    }
    fsDirClose(&handle);
    return true;
}

class SdZipWriter {
public:
    SdZipWriter(FsFileSystem &sd, const std::string &part)
        : m_sd(sd), m_part(part) {}
    ~SdZipWriter() {
        if (m_open) fsFileClose(&m_file);
    }

    bool Open(std::string *error) {
        const util::FsPath path(m_part);
        Result rc = fsFsCreateFile(&m_sd, path.c_str(), 0, 0);
        if (R_FAILED(rc)) {
            if (error != nullptr) *error = RcText("create backup part", rc);
            return false;
        }
        rc = fsFsOpenFile(&m_sd, path.c_str(), FsOpenMode_Write, &m_file);
        if (R_FAILED(rc)) {
            if (error != nullptr) *error = RcText("open backup part", rc);
            return false;
        }
        m_open = true;
        return true;
    }

    bool BeginStored(const std::string &name, std::string *error) {
        if (name.size() > 0xffffu || m_offset > 0xffffffffull) {
            if (error != nullptr) *error = "backup archive exceeds ZIP limits";
            return false;
        }
        std::vector<unsigned char> header;
        header.reserve(30 + name.size());
        Put32(header, kLocalSig);
        Put16(header, 20);
        Put16(header, 0x0808); /* UTF-8, sizes follow in a descriptor */
        Put16(header, 0);      /* stored */
        Put16(header, 0);
        Put16(header, 0);
        Put32(header, 0);
        Put32(header, 0);
        Put32(header, 0);
        Put16(header, static_cast<std::uint16_t>(name.size()));
        Put16(header, 0);
        header.insert(header.end(), name.begin(), name.end());
        if (!Write(header.data(), header.size(), error)) return false;
        m_current = ZipRecord{};
        m_current.path = name;
        m_current.local_offset = static_cast<std::uint32_t>(m_offset - header.size());
        m_crc = crc32(0L, Z_NULL, 0);
        m_size = 0;
        return true;
    }

    bool Append(const void *data, std::size_t size, std::string *error) {
        if (m_size + size > 0xffffffffull) {
            if (error != nullptr) *error = "backup member exceeds ZIP limits";
            return false;
        }
        m_crc = crc32(m_crc, static_cast<const Bytef *>(data),
                      static_cast<uInt>(size));
        m_size += size;
        return Write(data, size, error);
    }

    bool EndStored(std::string *error) {
        std::vector<unsigned char> descriptor;
        Put32(descriptor, kDescriptorSig);
        Put32(descriptor, static_cast<std::uint32_t>(m_crc));
        Put32(descriptor, static_cast<std::uint32_t>(m_size));
        Put32(descriptor, static_cast<std::uint32_t>(m_size));
        if (!Write(descriptor.data(), descriptor.size(), error)) return false;
        m_current.crc = static_cast<std::uint32_t>(m_crc);
        m_current.size = static_cast<std::uint32_t>(m_size);
        m_records.push_back(m_current);
        return true;
    }

    bool AddKnown(const std::string &name, const std::string &data,
                  std::string *error) {
        if (!BeginStored(name, error) || !Append(data.data(), data.size(), error) ||
            !EndStored(error)) return false;
        m_records.back().local_offset &= 0xffffffffu;
        const std::uint16_t flags = 0; /* descriptor zeros are valid for readers */
        (void)flags;
        return true;
    }

    bool Finish(std::string *error) {
        if (m_records.size() > 0xffffu || m_offset > 0xffffffffull) {
            if (error != nullptr) *error = "backup archive exceeds ZIP limits";
            return false;
        }
        const std::uint32_t central_offset = static_cast<std::uint32_t>(m_offset);
        std::vector<unsigned char> central;
        for (const ZipRecord &record : m_records) {
            Put32(central, kCentralSig);
            Put16(central, 20);
            Put16(central, 20);
            Put16(central, 0x0808);
            Put16(central, 0);
            Put16(central, 0);
            Put16(central, 0);
            Put32(central, record.crc);
            Put32(central, record.size);
            Put32(central, record.size);
            Put16(central, static_cast<std::uint16_t>(record.path.size()));
            Put16(central, 0);
            Put16(central, 0);
            Put16(central, 0);
            Put16(central, 0);
            Put32(central, 0);
            Put32(central, record.local_offset);
            central.insert(central.end(), record.path.begin(), record.path.end());
        }
        if (!Write(central.data(), central.size(), error)) return false;
        std::vector<unsigned char> end;
        Put32(end, kEndSig);
        Put16(end, 0);
        Put16(end, 0);
        Put16(end, static_cast<std::uint16_t>(m_records.size()));
        Put16(end, static_cast<std::uint16_t>(m_records.size()));
        Put32(end, static_cast<std::uint32_t>(central.size()));
        Put32(end, central_offset);
        Put16(end, 0);
        if (!Write(end.data(), end.size(), error)) return false;
        fsFileClose(&m_file);
        m_open = false;
        return true;
    }

    const std::vector<ZipRecord> &Records() const { return m_records; }

private:
    bool Write(const void *data, std::size_t size, std::string *error) {
        if (!WriteAt(m_file, m_offset, data, size, error)) return false;
        m_offset += size;
        return true;
    }

    FsFileSystem &m_sd;
    std::string m_part;
    FsFile m_file{};
    bool m_open{false};
    std::uint64_t m_offset{0};
    uLong m_crc{0};
    std::uint64_t m_size{0};
    ZipRecord m_current{};
    std::vector<ZipRecord> m_records;
};

std::string JsonString(const std::string &value) {
    std::string out = "\"";
    for (const unsigned char c : value) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c < 0x20) {
            char escape[7]{};
            std::snprintf(escape, sizeof(escape), "\\u%04x", c);
            out += escape;
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    out.push_back('"');
    return out;
}

std::string Manifest(const std::string &name,
                     const std::vector<BackupNode> &nodes,
                     const std::vector<ZipRecord> &records,
                     std::uint64_t total, std::time_t now) {
    std::string out = "{\n";
    out += "  \"schemaVersion\": 1,\n  \"root\": \"save\",\n";
    out += "  \"generatedAt\": " + JsonString(util::FormatUnixTimeUtc(now)) + ",\n";
    out += "  \"totalFiles\": " + std::to_string(records.size()) + ",\n";
    out += "  \"totalBytes\": " + std::to_string(total) + ",\n";
    out += "  \"directories\": [";
    bool first = true;
    for (const auto &node : nodes) {
        if (!node.directory) continue;
        if (!first) out += ",";
        out += "\n    " + JsonString(node.path);
        first = false;
    }
    out += first ? "],\n" : "\n  ],\n";
    out += "  \"files\": [";
    for (std::size_t i = 0; i < records.size(); ++i) {
        const auto &r = records[i];
        if (i != 0) out += ",";
        char crc[16]{};
        std::snprintf(crc, sizeof(crc), "0x%08x", r.crc);
        out += "\n    {\"path\":" + JsonString(r.path) +
               ",\"size\":" + std::to_string(r.size) +
               ",\"crc32\":" + JsonString(crc) + "}";
    }
    out += records.empty() ? "]\n}\n" : "\n  ]\n}\n";
    (void)name;
    return out;
}

bool DeleteTree(FsFileSystem &fs, const std::string &directory,
                bool root, std::string *error) {
    const util::FsPath dir(directory);
    FsDir handle{};
    Result rc = fsFsOpenDirectory(
        &fs, dir.c_str(), FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles,
        &handle);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = RcText("open directory for replace", rc);
        return false;
    }
    std::array<FsDirectoryEntry, 16> entries{};
    std::vector<std::string> names;
    std::vector<bool> dirs;
    while (true) {
        s64 count = 0;
        rc = fsDirRead(&handle, &count, entries.size(), entries.data());
        if (R_FAILED(rc)) {
            fsDirClose(&handle);
            if (error != nullptr) *error = RcText("enumerate directory for replace", rc);
            return false;
        }
        if (count == 0) break;
        const std::size_t n = std::min(
            static_cast<std::size_t>(count), entries.size());
        for (std::size_t i = 0; i < n; ++i) {
            const std::string name(entries[i].name);
            if (root && IsAgentFile(name)) continue;
            names.push_back(name);
            dirs.push_back(entries[i].type == FsDirEntryType_Dir);
        }
    }
    fsDirClose(&handle);
    for (std::size_t i = 0; i < names.size(); ++i) {
        const std::string child = directory == "/" ? "/" + names[i]
                                                   : directory + "/" + names[i];
        if (dirs[i]) {
            if (!DeleteTree(fs, child, false, error)) return false;
            const util::FsPath arg(child);
            rc = fsFsDeleteDirectory(&fs, arg.c_str());
        } else {
            const util::FsPath arg(child);
            rc = fsFsDeleteFile(&fs, arg.c_str());
        }
        if (R_FAILED(rc)) {
            if (error != nullptr) *error = RcText("delete old save entry", rc);
            return false;
        }
    }
    return true;
}

bool VerifyRestoredSave(RandomReader &source, std::string *error) {
    ZipReader zip;
    if (!zip.Open(&source, error)) return false;
    FsSaveDataAttribute attr = AcnhAttribute();
    FsFileSystem save{};
    Result rc = fsOpenReadOnlySaveDataFileSystem(
        &save, FsSaveDataSpaceId_User, &attr);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = RcText("reopen restored save", rc);
        return false;
    }
    std::vector<unsigned char> buffer(kIoBuffer);
    for (const ZipEntry &entry : zip.Entries()) {
        if (entry.directory || IsAgentFile(entry.path) ||
            IsArchiveManifest(entry.path)) continue;
        const util::FsPath path("/" + entry.path);
        FsFile file{};
        rc = fsFsOpenFile(&save, path.c_str(), FsOpenMode_Read, &file);
        if (R_FAILED(rc)) {
            fsFsClose(&save);
            if (error != nullptr) *error = RcText("reopen restored member", rc);
            return false;
        }
        s64 actual_size = 0;
        rc = fsFileGetSize(&file, &actual_size);
        if (R_FAILED(rc) || actual_size < 0 ||
            static_cast<std::uint64_t>(actual_size) != entry.uncompressed_size) {
            fsFileClose(&file);
            fsFsClose(&save);
            if (error != nullptr) *error = "restored member has the wrong size";
            return false;
        }
        uLong crc = crc32(0L, Z_NULL, 0);
        std::uint64_t offset = 0;
        while (offset < entry.uncompressed_size) {
            const std::size_t want = static_cast<std::size_t>(
                std::min<std::uint64_t>(buffer.size(), entry.uncompressed_size - offset));
            if (!ReadAt(file, offset, buffer.data(), want)) {
                fsFileClose(&file);
                fsFsClose(&save);
                if (error != nullptr) *error = "could not read back restored member";
                return false;
            }
            crc = crc32(crc, buffer.data(), static_cast<uInt>(want));
            offset += want;
        }
        fsFileClose(&file);
        if (static_cast<std::uint32_t>(crc) != entry.crc32) {
            fsFsClose(&save);
            if (error != nullptr) *error = "restored member failed its CRC check";
            return false;
        }
    }
    fsFsClose(&save);
    return true;
}

}  // namespace

bool GameRunning(std::string *error) {
    bool running = false;
    if (!env::QueryApplicationRunning(kAcnhTitleId, &running, error)) {
        return true; /* fail closed: the caller may not start a destructive operation */
    }
    return running;
}

bool EnsureSaveDirectories(FsFileSystem &sd, std::string *error) {
    for (const char *name : {kSaveRoot, kImportRoot}) {
        const util::FsPath path(name);
        const Result rc = fsFsCreateDirectory(&sd, path.c_str());
        if (R_FAILED(rc) && rc != 0x00000402) {
            if (error != nullptr) *error = RcText("create Manager save directory", rc);
            return false;
        }
    }
    return true;
}

OperationResult ValidateArchive(FsFileSystem &sd, const std::string &path) {
    OperationResult result{};
    result.path = path;
    NamedFileReader source(sd, path);
    if (!source.Open(&result.error)) return result;
    ZipReader zip;
    if (!zip.Open(&source, &result.error)) return result;
    bool saw_game_file = false;
    if (!zip.ReadAll(
            [&](const ZipEntry &entry) {
                if (!entry.directory && !IsAgentFile(entry.path) &&
                    !IsArchiveManifest(entry.path)) {
                    saw_game_file = true;
                }
                return true;
            },
            [](const void *, std::size_t) { return true; }, &result.error)) {
        return result;
    }
    if (!saw_game_file) {
        result.error = "archive contains no ACNH save files";
        return result;
    }
    result.ok = true;
    result.bytes = zip.ArchiveBytes();
    for (const ZipEntry &entry : zip.Entries()) {
        if (!entry.directory) ++result.files;
    }
    return result;
}

bool SetArchiveComment(FsFileSystem &sd, const std::string &path,
                       const std::string &comment, std::string *error) {
    if (comment.size() > 65535) {
        if (error != nullptr) *error = "archive metadata is too large";
        return false;
    }
    const util::FsPath file_path(path);
    FsFile file{};
    Result rc = fsFsOpenFile(&sd, file_path.c_str(),
                             FsOpenMode_Read | FsOpenMode_Write, &file);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = RcText("open archive metadata target", rc);
        return false;
    }
    s64 file_size = 0;
    rc = fsFileGetSize(&file, &file_size);
    if (R_FAILED(rc) || file_size < 22) {
        fsFileClose(&file);
        if (error != nullptr) *error = "archive metadata target is invalid";
        return false;
    }
    const std::uint64_t size = static_cast<std::uint64_t>(file_size);
    const std::size_t tail_size = static_cast<std::size_t>(
        std::min<std::uint64_t>(size, 65557));
    std::vector<unsigned char> tail(tail_size);
    if (!ReadAt(file, size - tail_size, tail.data(), tail.size())) {
        fsFileClose(&file);
        if (error != nullptr) *error = "could not read archive directory";
        return false;
    }
    std::size_t end_pos = tail.size();
    for (std::size_t i = tail.size() >= 22 ? tail.size() - 22 + 1 : 0;
         i-- > 0;) {
        const std::uint32_t signature =
            static_cast<std::uint32_t>(tail[i]) |
            (static_cast<std::uint32_t>(tail[i + 1]) << 8) |
            (static_cast<std::uint32_t>(tail[i + 2]) << 16) |
            (static_cast<std::uint32_t>(tail[i + 3]) << 24);
        const std::size_t length =
            static_cast<std::size_t>(tail[i + 20] | (tail[i + 21] << 8));
        if (signature == kEndSig && i + 22 + length == tail.size()) {
            end_pos = i;
            break;
        }
    }
    if (end_pos == tail.size()) {
        fsFileClose(&file);
        if (error != nullptr) *error = "archive end record is missing";
        return false;
    }
    const std::uint64_t end_offset = size - tail_size + end_pos;
    std::array<unsigned char, 22> end{};
    std::copy_n(tail.data() + end_pos, end.size(), end.data());
    end[20] = static_cast<unsigned char>(comment.size());
    end[21] = static_cast<unsigned char>(comment.size() >> 8);
    rc = fsFileSetSize(&file, static_cast<s64>(end_offset + end.size() + comment.size()));
    if (R_SUCCEEDED(rc)) {
        rc = fsFileWrite(&file, static_cast<s64>(end_offset), end.data(), end.size(),
                         FsWriteOption_Flush);
    }
    if (R_SUCCEEDED(rc)) {
        rc = fsFileWrite(&file, static_cast<s64>(end_offset + end.size()),
                         comment.data(), comment.size(), FsWriteOption_Flush);
    }
    fsFileClose(&file);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = RcText("write archive metadata", rc);
        return false;
    }
    return true;
}

OperationResult BackupCurrent(FsFileSystem &sd, const char *directory) {
    OperationResult result{};
    std::vector<BackupNode> nodes;
    std::uint64_t total = 0;
    FsSaveDataAttribute attr = AcnhAttribute();
    FsFileSystem save{};
    Result rc = fsOpenReadOnlySaveDataFileSystem(
        &save, FsSaveDataSpaceId_User, &attr);
    if (R_FAILED(rc)) {
        result.error = RcText("open ACNH save for backup", rc);
        return result;
    }
    if (!CollectNodes(save, "", "", true, &nodes, &total, &result.error)) {
        fsFsClose(&save);
        return result;
    }

    const std::time_t now = std::time(nullptr);
    std::string stamp = util::FormatUnixTimeUtc(now);
    stamp.erase(std::remove_if(stamp.begin(), stamp.end(),
                               [](char c) { return c == '-' || c == ':'; }),
                stamp.end());
    if (!stamp.empty() && stamp.back() == 'Z') stamp.pop_back();
    u64 random = 0;
    randomGet(&random, sizeof(random));
    char suffix[24]{};
    std::snprintf(suffix, sizeof(suffix), "-%08llx",
                  static_cast<unsigned long long>(random & 0xffffffffull));
    std::string name;
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        name = std::string(directory) + "/" + stamp + "Z" + suffix;
        if (attempt != 0) name += "-" + std::to_string(attempt);
        name += ".zip";
        const util::FsPath final_path(name);
        FsFile probe{};
        const Result exists = fsFsOpenFile(&sd, final_path.c_str(),
                                           FsOpenMode_Read, &probe);
        if (R_FAILED(exists)) break;
        fsFileClose(&probe);
    }
    const std::string part = name + ".part";
    SdZipWriter writer(sd, part);
    if (!writer.Open(&result.error)) {
        fsFsClose(&save);
        return result;
    }

    std::vector<unsigned char> buffer(kIoBuffer);
    for (const BackupNode &node : nodes) {
        if (node.directory) continue;
        if (!writer.BeginStored(node.path, &result.error)) {
            fsFsClose(&save);
            return result;
        }
        const util::FsPath source_path("/" + node.path);
        FsFile input{};
        rc = fsFsOpenFile(&save, source_path.c_str(), FsOpenMode_Read, &input);
        if (R_FAILED(rc)) {
            result.error = RcText("open save file for backup", rc);
            fsFsClose(&save);
            return result;
        }
        std::uint64_t offset = 0;
        while (offset < node.size) {
            const std::size_t want = static_cast<std::size_t>(
                std::min<std::uint64_t>(buffer.size(), node.size - offset));
            if (!ReadAt(input, offset, buffer.data(), want) ||
                !writer.Append(buffer.data(), want, &result.error)) {
                if (result.error.empty()) result.error = "read failed during save backup";
                fsFileClose(&input);
                fsFsClose(&save);
                return result;
            }
            offset += want;
        }
        fsFileClose(&input);
        if (!writer.EndStored(&result.error)) {
            fsFsClose(&save);
            return result;
        }
    }
    fsFsClose(&save);

    std::string manifest_name = "manifest.json";
    for (unsigned n = 1; n < 1000; ++n) {
        bool collision = false;
        for (const BackupNode &node : nodes) {
            if (node.path == manifest_name) collision = true;
        }
        if (!collision) break;
        manifest_name = "manifest." + std::to_string(n) + ".json";
    }
    /* The manifest is assembled from the same independent member records,
       not from game-controlled data. */
    const std::vector<ZipRecord> records = writer.Records();
    std::string manifest = Manifest(manifest_name, nodes, records, total, now);
    if (!writer.AddKnown(manifest_name, manifest, &result.error) ||
        !writer.Finish(&result.error)) {
        const util::FsPath part_path(part);
        fsFsDeleteFile(&sd, part_path.c_str());
        return result;
    }
    const std::string comment =
        "{\"schemaVersion\":1,\"kind\":\"automatic-backup\",\"receivedAt\":" +
        JsonString(util::FormatUnixTimeUtc(now)) + ",\"receivedAtUnix\":" +
        std::to_string(static_cast<long long>(now)) +
        ",\"source\":\"manager\"}";
    if (!SetArchiveComment(sd, part, comment, &result.error)) {
        const util::FsPath failed_part(part);
        fsFsDeleteFile(&sd, failed_part.c_str());
        return result;
    }
    const util::FsPath from(part);
    const util::FsPath to(name);
    rc = fsFsRenameFile(&sd, from.c_str(), to.c_str());
    if (R_SUCCEEDED(rc)) rc = fsFsCommit(&sd);
    if (R_FAILED(rc)) {
        result.error = RcText("finish save backup", rc);
        return result;
    }
    const OperationResult verify = ValidateArchive(sd, name);
    if (!verify.ok) {
        fsFsDeleteFile(&sd, to.c_str());
        (void)fsFsCommit(&sd);
        result.error = "backup verification failed: " + verify.error;
        return result;
    }
    result.ok = true;
    result.path = name;
    result.bytes = total;
    result.files = static_cast<std::uint32_t>(records.size());
    return result;
}

namespace {

void ReadArchiveCommentMetadata(FsFileSystem &sd, const std::string &path,
                                RestorePoint *point) {
    const util::FsPath file_path(path);
    FsFile file{};
    if (R_FAILED(fsFsOpenFile(&sd, file_path.c_str(), FsOpenMode_Read, &file))) {
        return;
    }
    s64 raw_size = 0;
    if (R_FAILED(fsFileGetSize(&file, &raw_size)) || raw_size < 22) {
        fsFileClose(&file);
        return;
    }
    const std::uint64_t size = static_cast<std::uint64_t>(raw_size);
    const std::size_t tail_size = static_cast<std::size_t>(
        std::min<std::uint64_t>(size, 65557));
    std::vector<unsigned char> tail(tail_size);
    if (!ReadAt(file, size - tail_size, tail.data(), tail.size())) {
        fsFileClose(&file);
        return;
    }
    fsFileClose(&file);
    for (std::size_t i = tail.size() >= 22 ? tail.size() - 22 + 1 : 0;
         i-- > 0;) {
        const std::uint32_t signature =
            static_cast<std::uint32_t>(tail[i]) |
            (static_cast<std::uint32_t>(tail[i + 1]) << 8) |
            (static_cast<std::uint32_t>(tail[i + 2]) << 16) |
            (static_cast<std::uint32_t>(tail[i + 3]) << 24);
        const std::size_t length =
            static_cast<std::size_t>(tail[i + 20] | (tail[i + 21] << 8));
        if (signature != kEndSig || i + 22 + length != tail.size()) continue;
        if (length == 0) return;
        const std::string text(
            reinterpret_cast<const char *>(tail.data() + i + 22), length);
        json::Value metadata;
        std::string parse_error;
        if (!json::Parse(text, &metadata, &parse_error) || !metadata.IsObject()) return;
        const json::Value *name = metadata.Find("originalName");
        const json::Value *received = metadata.Find("receivedAt");
        const json::Value *received_unix = metadata.Find("receivedAtUnix");
        const json::Value *source = metadata.Find("source");
        if (name != nullptr && name->IsString() && !name->string.empty() &&
            name->string.size() <= 512) {
            point->display_name = name->string;
        }
        if (received != nullptr && received->IsString() &&
            received->string.size() <= 64) {
            point->received_at = received->string;
        }
        if (received_unix != nullptr && received_unix->IsNumber() &&
            received_unix->number >= 0) {
            point->received_unix =
                static_cast<std::int64_t>(received_unix->number);
        } else if (!point->received_at.empty()) {
            (void)util::ParseUtcTimestamp(point->received_at,
                                          &point->received_unix);
        }
        if (point->received_unix > 0) {
            point->received_local =
                util::FormatUnixTimeLocal(point->received_unix);
        }
        if (source != nullptr && source->IsString() && source->string.size() <= 32) {
            point->source = source->string;
        }
        return;
    }
}

std::vector<RestorePoint> ListArchiveDirectory(FsFileSystem &sd,
                                               const char *directory,
                                               std::string *error) {
    std::vector<RestorePoint> out;
    const util::FsPath root(directory);
    FsDir handle{};
    Result rc = fsFsOpenDirectory(&sd, root.c_str(), FsDirOpenMode_ReadFiles,
                                  &handle);
    if (R_FAILED(rc)) {
        if (error != nullptr && error->empty()) {
            *error = RcText("open save archives", rc);
        }
        return out;
    }
    std::array<FsDirectoryEntry, 16> entries{};
    while (true) {
        s64 count = 0;
        rc = fsDirRead(&handle, &count, entries.size(), entries.data());
        if (R_FAILED(rc)) break;
        if (count == 0) break;
        const std::size_t n = std::min(
            static_cast<std::size_t>(count), entries.size());
        for (std::size_t i = 0; i < n; ++i) {
            const std::string name(entries[i].name);
            if (entries[i].type == FsDirEntryType_File &&
                name.size() > 4 && name.compare(name.size() - 4, 4, ".zip") == 0) {
                RestorePoint point{};
                point.name = std::string(directory) + "/" + name;
                point.bytes = static_cast<std::uint64_t>(entries[i].file_size);
                ReadArchiveCommentMetadata(sd, point.name, &point);
                if (point.received_unix <= 0 &&
                    std::string_view(directory) == kSaveRoot &&
                    name.size() >= 16 && name[8] == 'T' && name[15] == 'Z') {
                    const std::string utc =
                        name.substr(0, 4) + "-" + name.substr(4, 2) + "-" +
                        name.substr(6, 2) + "T" + name.substr(9, 2) + ":" +
                        name.substr(11, 2) + ":" + name.substr(13, 2) + "Z";
                    if (util::ParseUtcTimestamp(utc, &point.received_unix)) {
                        point.received_at = utc;
                        point.received_local =
                            util::FormatUnixTimeLocal(point.received_unix);
                    }
                }
                out.push_back(std::move(point));
            }
        }
    }
    fsDirClose(&handle);
    std::sort(out.begin(), out.end(),
              [](const RestorePoint &a, const RestorePoint &b) {
                  return a.name > b.name;
              });
    return out;
}

}  // namespace

std::vector<RestorePoint> ListRestorePoints(FsFileSystem &sd,
                                            std::string *error) {
    return ListArchiveDirectory(sd, kSaveRoot, error);
}

std::vector<RestorePoint> ListImportArchives(FsFileSystem &sd,
                                             std::string *error) {
    return ListArchiveDirectory(sd, kImportRoot, error);
}

bool DeleteArchive(FsFileSystem &sd, const std::string &path,
                   std::string *error) {
    const std::string backups = std::string(kSaveRoot) + "/";
    const std::string imports = std::string(kImportRoot) + "/";
    const bool in_backups = path.rfind(backups, 0) == 0;
    const bool in_imports = path.rfind(imports, 0) == 0;
    const std::size_t filename_start = in_backups
        ? backups.size() : in_imports ? imports.size() : std::string::npos;
    if (filename_start == std::string::npos ||
        path.find('/', filename_start) != std::string::npos ||
        !(path.size() > filename_start + 4) ||
        path.compare(path.size() - 4, 4, ".zip") != 0) {
        if (error != nullptr) *error = "invalid managed archive path";
        return false;
    }
    const util::FsPath target(path);
    Result rc = fsFsDeleteFile(&sd, target.c_str());
    if (R_SUCCEEDED(rc)) rc = fsFsCommit(&sd);
    if (R_FAILED(rc) && error != nullptr) *error = RcText("delete save package", rc);
    return R_SUCCEEDED(rc);
}

bool RenameArchive(FsFileSystem &sd, const std::string &path,
                   std::string_view requested_name,
                   const std::vector<RestorePoint> &archives,
                   std::size_t selected, std::string *error) {
    const std::string backups = std::string(kSaveRoot) + "/";
    const std::string imports = std::string(kImportRoot) + "/";
    const bool in_backups = path.rfind(backups, 0) == 0;
    const bool in_imports = path.rfind(imports, 0) == 0;
    const std::size_t filename_start = in_backups
        ? backups.size() : in_imports ? imports.size() : std::string::npos;
    if (filename_start == std::string::npos ||
        path.find('/', filename_start) != std::string::npos ||
        !(path.size() > filename_start + 4) ||
        path.compare(path.size() - 4, 4, ".zip") != 0) {
        if (error != nullptr) *error = "invalid managed archive path";
        return false;
    }
    if (selected >= archives.size() || archives[selected].name != path) {
        if (error != nullptr) *error = "selected archive is no longer current";
        return false;
    }
    std::string normalized;
    if (!NormalizeArchiveDisplayName(requested_name, &normalized, error))
        return false;
    if (!normalized.empty()) {
        for (std::size_t i = 0; i < archives.size(); ++i) {
            if (i != selected && archives[i].display_name == normalized) {
                if (error != nullptr) *error = "an archive with this name already exists";
                return false;
            }
        }
    }

    const auto read_comment = [&](const std::string &source_path,
                                  std::string *comment, std::string *read_error) {
        const util::FsPath file_path(source_path);
        FsFile file{};
        Result open = fsFsOpenFile(&sd, file_path.c_str(), FsOpenMode_Read, &file);
        if (R_FAILED(open)) {
            if (read_error != nullptr) *read_error = RcText("open archive comment", open);
            return false;
        }
        s64 raw_size = 0;
        Result rc = fsFileGetSize(&file, &raw_size);
        if (R_FAILED(rc) || raw_size < 22) {
            fsFileClose(&file);
            if (read_error != nullptr) *read_error = "archive metadata target is invalid";
            return false;
        }
        const std::uint64_t size = static_cast<std::uint64_t>(raw_size);
        const std::size_t tail_size = static_cast<std::size_t>(
            std::min<std::uint64_t>(size, 65557));
        std::vector<unsigned char> tail(tail_size);
        if (!ReadAt(file, size - tail_size, tail.data(), tail.size())) {
            fsFileClose(&file);
            if (read_error != nullptr) *read_error = "could not read archive directory";
            return false;
        }
        fsFileClose(&file);
        comment->clear();
        for (std::size_t i = tail.size() >= 22 ? tail.size() - 22 + 1 : 0;
             i-- > 0;) {
            const std::uint32_t signature =
                static_cast<std::uint32_t>(tail[i]) |
                (static_cast<std::uint32_t>(tail[i + 1]) << 8) |
                (static_cast<std::uint32_t>(tail[i + 2]) << 16) |
                (static_cast<std::uint32_t>(tail[i + 3]) << 24);
            const std::size_t length =
                static_cast<std::size_t>(tail[i + 20] | (tail[i + 21] << 8));
            if (signature == kEndSig && i + 22 + length == tail.size()) {
                comment->assign(
                    reinterpret_cast<const char *>(tail.data() + i + 22), length);
                return true;
            }
        }
        if (read_error != nullptr) *read_error = "archive end record is missing";
        return false;
    };

    std::string existing_comment;
    if (!read_comment(path, &existing_comment, error)) return false;
    std::string updated_comment;
    if (!UpdateArchiveCommentName(existing_comment, normalized,
                                  &updated_comment, error)) {
        return false;
    }

    /* Only the EOCD tail carries the display name. Rewriting that tail keeps the
       operation independent of archive size; copying or inflating a 20+ MiB
       backup merely to rename its label would block the UI for seconds. */
    if (!SetArchiveComment(sd, path, updated_comment, error)) return false;
    std::string verify_comment;
    if (!read_comment(path, &verify_comment, error) ||
        verify_comment != updated_comment) {
        if (error != nullptr && error->empty())
            *error = "renamed archive comment did not read back identically";
        return false;
    }
    const Result rc = fsFsCommit(&sd);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = RcText("commit renamed archive", rc);
        return false;
    }
    return true;
}

OperationResult ImportArchive(FsFileSystem &sd, const std::string &archive) {
    OperationResult result{};
    result.path = archive;
    std::string error;
    if (GameRunning(&error)) {
        result.error = error.empty() ? "ACNH is still running; close it and reopen Manager"
                                     : error;
        return result;
    }
    OperationResult valid = ValidateArchive(sd, archive);
    if (!valid.ok) {
        result.error = valid.error;
        return result;
    }
    OperationResult backup = BackupCurrent(sd, kSaveRoot);
    if (!backup.ok) {
        result.error = "mandatory backup failed: " + backup.error;
        return result;
    }
    result.files = backup.files;
    NamedFileReader source(sd, archive);
    if (!source.Open(&result.error)) return result;
    FsSaveDataAttribute attr = AcnhAttribute();
    FsFileSystem save{};
    Result rc = fsOpenSaveDataFileSystem(&save, FsSaveDataSpaceId_User, &attr);
    if (R_FAILED(rc)) {
        result.error = RcText("open ACNH save for restore", rc);
        return result;
    }
    ZipReader zip;
    if (!zip.Open(&source, &result.error)) {
        fsFsClose(&save);
        return result;
    }
    if (!DeleteTree(save, "/", true, &result.error)) {
        fsFsClose(&save);
        return result;
    }
    rc = fsFsCommit(&save);
    if (R_FAILED(rc)) {
        result.error = RcText("commit cleared save", rc);
        fsFsClose(&save);
        return result;
    }

    FsFile output{};
    bool output_open = false;
    std::string output_path;
    std::uint64_t output_offset = 0;
    std::uint64_t since_commit = 0;
    const auto close_output = [&]() {
        if (output_open) fsFileClose(&output);
        output_open = false;
    };
    if (!zip.ReadAll(
            [&](const ZipEntry &entry) {
                close_output();
                if (IsAgentFile(entry.path) || IsArchiveManifest(entry.path)) {
                    output_path.clear();
                    return true;
                }
                if (!EnsureRelativeDirectories(save, entry.path, &result.error)) {
                    return false;
                }
                output_path = "/" + entry.path;
                const util::FsPath path(output_path);
                rc = fsFsCreateFile(&save, path.c_str(), 0, 0);
                if (R_FAILED(rc)) {
                    result.error = RcText("create restored file", rc);
                    return false;
                }
                rc = fsFsOpenFile(&save, path.c_str(), FsOpenMode_Write, &output);
                if (R_FAILED(rc)) {
                    result.error = RcText("open restored file", rc);
                    return false;
                }
                output_open = true;
                output_offset = 0;
                return true;
            },
            [&](const void *bytes, std::size_t size) {
                if (!output_open) return true;
                if (!WriteAt(output, output_offset, bytes, size, &result.error)) {
                    return false;
                }
                output_offset += size;
                since_commit += size;
                if (since_commit < kCommitWindow) return true;
                fsFileClose(&output);
                output_open = false;
                rc = fsFsCommit(&save);
                if (R_FAILED(rc)) {
                    result.error = RcText("commit restored save", rc);
                    return false;
                }
                const util::FsPath path(output_path);
                rc = fsFsOpenFile(&save, path.c_str(), FsOpenMode_Write, &output);
                if (R_FAILED(rc)) {
                    result.error = RcText("reopen restored file", rc);
                    return false;
                }
                output_open = true;
                since_commit = 0;
                return true;
            },
            &result.error)) {
        close_output();
        fsFsClose(&save);
        return result;
    }
    close_output();
    rc = fsFsCommit(&save);
    if (R_FAILED(rc)) {
        result.error = RcText("commit restored save", rc);
        fsFsClose(&save);
        return result;
    }
    fsFsClose(&save);
    NamedFileReader verify_source(sd, archive);
    if (!verify_source.Open(&result.error) ||
        !VerifyRestoredSave(verify_source, &result.error)) {
        return result;
    }
    result.ok = true;
    result.files = valid.files;
    result.bytes = valid.bytes;
    return result;
}

}  // namespace acnh_manager::save
