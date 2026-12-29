#include "agent_log.hpp"

#include <switch.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace acnh_manager::agent_log {
namespace {

constexpr const char *kLogPath = "/agent.log";
constexpr std::uint64_t kAcnhTitleId = 0x01006F8002326000ull;
constexpr std::size_t kMaxReadBytes = 64 * 1024;

FsSaveDataAttribute AcnhDeviceSave() {
    FsSaveDataAttribute attr{};
    attr.application_id = kAcnhTitleId;
    attr.save_data_type = FsSaveDataType_Device;
    return attr;
}

std::string ResultText(const char *operation, Result rc) {
    char text[128]{};
    std::snprintf(text, sizeof(text), "%s rc=0x%08X", operation,
                  static_cast<unsigned>(rc));
    return text;
}

} // namespace

ReadResult Read() {
    ReadResult out{};
    FsSaveDataAttribute attr = AcnhDeviceSave();
    FsFileSystem save{};
    Result rc = fsOpenReadOnlySaveDataFileSystem(
        &save, FsSaveDataSpaceId_User, &attr);
    if (R_FAILED(rc)) {
        out.error = ResultText("open ACNH save read-only", rc);
        return out;
    }

    FsFile file{};
    rc = fsFsOpenFile(&save, kLogPath, FsOpenMode_Read, &file);
    if (R_FAILED(rc)) {
        fsFsClose(&save);
        if (rc != 0x00000202) {
            out.error = ResultText("open /agent.log", rc);
        }
        return out;
    }

    out.found = true;
    s64 size = 0;
    rc = fsFileGetSize(&file, &size);
    if (R_FAILED(rc)) {
        out.error = ResultText("read /agent.log size", rc);
        fsFileClose(&file);
        fsFsClose(&save);
        return out;
    }
    std::uint64_t remaining = size > 0
        ? static_cast<std::uint64_t>(size) : 0;
    if (remaining > kMaxReadBytes) remaining = kMaxReadBytes;

    char buffer[4096]{};
    std::uint64_t offset = 0;
    while (remaining > 0) {
        const std::size_t want = remaining < sizeof(buffer)
            ? static_cast<std::size_t>(remaining) : sizeof(buffer);
        u64 actual = 0;
        rc = fsFileRead(&file, static_cast<s64>(offset), buffer, want,
                        FsReadOption_None, &actual);
        if (R_FAILED(rc) || actual > want) {
            out.error = ResultText("read /agent.log", R_FAILED(rc) ? rc : 0xD401);
            out.found = false;
            out.text.clear();
            break;
        }
        if (actual == 0) break;
        out.text.append(buffer, static_cast<std::size_t>(actual));
        offset += actual;
        remaining -= actual;
    }

    fsFileClose(&file);
    fsFsClose(&save);
    return out;
}

bool Enable(std::string *error) {
    FsSaveDataAttribute attr = AcnhDeviceSave();
    FsFileSystem save{};
    Result rc = fsOpenSaveDataFileSystem(&save, FsSaveDataSpaceId_User, &attr);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = ResultText("open ACNH save writable", rc);
        return false;
    }

    FsFile existing{};
    const Result existing_rc =
        fsFsOpenFile(&save, kLogPath, FsOpenMode_Read, &existing);
    if (R_SUCCEEDED(existing_rc)) {
        fsFileClose(&existing);
        fsFsClose(&save);
        return true; /* already enabled: never overwrite the log */
    }
    if (existing_rc != 0x00000202) {
        if (error != nullptr) *error = ResultText("inspect /agent.log", existing_rc);
        fsFsClose(&save);
        return false;
    }

    rc = fsFsCreateFile(&save, kLogPath, 0, 0);
    if (R_SUCCEEDED(rc)) rc = fsFsCommit(&save);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = ResultText("create /agent.log", rc);
        (void)fsFsDeleteFile(&save, kLogPath);
        (void)fsFsCommit(&save);
        fsFsClose(&save);
        return false;
    }
    fsFsClose(&save);
    return true;
}

bool Disable(std::string *error) {
    FsSaveDataAttribute attr = AcnhDeviceSave();
    FsFileSystem save{};
    Result rc = fsOpenSaveDataFileSystem(&save, FsSaveDataSpaceId_User, &attr);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = ResultText("open ACNH save writable", rc);
        return false;
    }
    rc = fsFsDeleteFile(&save, kLogPath);
    if (rc == 0x00000202) {
        fsFsClose(&save);
        return true;
    }
    if (R_SUCCEEDED(rc)) rc = fsFsCommit(&save);
    if (R_FAILED(rc) && error != nullptr) {
        *error = ResultText("delete /agent.log", rc);
    }
    fsFsClose(&save);
    return R_SUCCEEDED(rc);
}

} // namespace acnh_manager::agent_log
