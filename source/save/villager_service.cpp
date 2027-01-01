#include "save/villager_service.hpp"

#include "log.hpp"
#include "save/acnh_codec.hpp"
#include "save/manager.hpp"
#include "save/villager_templates.hpp"
#include "util/sha256.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace acnh_manager::save {
namespace {

struct StoredSnapshot {
    acnh::MainPair pair;
    std::vector<std::uint8_t> decrypted;
    std::string digest;
};

villagers::TemplateTable &LoadedTemplates() {
    static std::vector<templates::Pair> storage;
    static villagers::TemplateTable table;
    if (!table.empty()) return table;
    std::size_t size = 0;
    const std::uint8_t *pack = templates::Embedded(&size);
    std::vector<std::string> ids;
    std::string error;
    if (!templates::Ids(pack, size, &ids, &error)) return table;
    storage.reserve(ids.size());
    for (const std::string &id : ids) {
        templates::Pair pair{};
        if (!templates::Decode(pack, size, id, &pair, &error)) {
            storage.clear();
            table.clear();
            return table;
        }
        storage.push_back(std::move(pair));
    }
    for (std::size_t i = 0; i < ids.size(); ++i) {
        table.emplace(ids[i], villagers::TemplatePair{
            storage[i].animal.data(), storage[i].house.data()});
    }
    return table;
}

bool ReadFile(FsFileSystem &save, const char *path,
              std::vector<std::uint8_t> *out, std::string *error) {
    FsFile file{};
    Result rc = fsFsOpenFile(&save, path, FsOpenMode_Read, &file);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = std::string("open ") + path + " failed";
        return false;
    }
    s64 length = 0;
    rc = fsFileGetSize(&file, &length);
    if (R_FAILED(rc) || length <= 0) {
        fsFileClose(&file);
        if (error != nullptr) *error = std::string("size ") + path + " failed";
        return false;
    }
    out->assign(static_cast<std::size_t>(length), 0);
    u64 got = 0;
    rc = fsFileRead(&file, 0, out->data(), out->size(), FsReadOption_None, &got);
    fsFileClose(&file);
    if (R_FAILED(rc) || got != out->size()) {
        if (error != nullptr) *error = std::string("read ") + path + " failed";
        return false;
    }
    return true;
}

bool ReadSnapshot(StoredSnapshot *snapshot, std::string *error) {
    if (GameRunning(error)) {
        if (error != nullptr && error->empty()) *error = "ACNH is running";
        return false;
    }
    FsSaveDataAttribute attr{};
    attr.application_id = 0x01006F8002326000ull;
    attr.save_data_type = FsSaveDataType_Device;
    FsFileSystem save{};
    Result rc = fsOpenReadOnlySaveDataFileSystem(&save, FsSaveDataSpaceId_User, &attr);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = "could not open ACNH Device Save";
        return false;
    }
    bool ok = ReadFile(save, "/mainHeader.dat", &snapshot->pair.header, error) &&
              ReadFile(save, "/main.dat", &snapshot->pair.data, error);
    fsFsClose(&save);
    if (!ok) return false;
    snapshot->digest = util::Sha256Hex(snapshot->pair.data.data(),
                                       snapshot->pair.data.size());
    snapshot->decrypted = snapshot->pair.data;
    StoredSnapshot decrypt_source{};
    decrypt_source.pair.header = snapshot->pair.header;
    decrypt_source.pair.data = snapshot->decrypted;
    if (!acnh::DecryptMain(&decrypt_source.pair, error)) return false;
    snapshot->decrypted = std::move(decrypt_source.pair.data);
    return true;
}

bool WriteFile(FsFileSystem &save, const char *path,
               const std::vector<std::uint8_t> &bytes,
               std::string *error) {
    FsFile file{};
    Result rc = fsFsOpenFile(&save, path, FsOpenMode_Write, &file);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = std::string("open ") + path + " for write failed";
        return false;
    }
    rc = fsFileSetSize(&file, static_cast<s64>(bytes.size()));
    if (R_FAILED(rc)) {
        fsFileClose(&file);
        if (error != nullptr) *error = std::string("size ") + path + " for write failed";
        return false;
    }
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const std::size_t count = std::min<std::size_t>(0x10000, bytes.size() - offset);
        rc = fsFileWrite(&file, static_cast<s64>(offset), bytes.data() + offset,
                         count, FsWriteOption_Flush);
        if (R_FAILED(rc)) break;
        offset += count;
    }
    fsFileClose(&file);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = std::string("write ") + path + " failed";
        return false;
    }
    return true;
}

}  // namespace

VillagerService::~VillagerService() {
    if (m_thread.joinable()) m_thread.join();
}

bool VillagerService::Busy() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_job.active;
}

VillagerJobView VillagerService::Current() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_job;
}

void VillagerService::SetPhase(const std::string &phase,
                               const std::string &error) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_log != nullptr && m_log->Enabled()) {
        m_log->Line("villager job: id=%s phase=%s error=%s",
                    m_job.job_id.c_str(), phase.c_str(),
                    error.empty() ? "-" : error.c_str());
    }
    m_job.phase = phase;
    m_job.error = error;
    if (phase == "succeeded" || phase == "rejected" ||
        phase == "failed_before_commit" || phase == "outcome_unknown") {
        m_job.active = false;
    }
}

bool VillagerService::List(std::vector<villagers::Resident> *residents,
                           std::vector<std::uint8_t> *empty_slots,
                           std::string *digest, std::string *error) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_cache_valid) {
            *residents = m_cached_residents;
            *empty_slots = m_cached_empty_slots;
            *digest = m_cached_digest;
            return true;
        }
    }
    StoredSnapshot snapshot{};
    if (!ReadSnapshot(&snapshot, error)) return false;
    villagers::TemplateTable &table = LoadedTemplates();
    if (table.size() != 417) {
        if (error != nullptr) *error = "embedded villager template pack is invalid";
        return false;
    }
    villagers::Result listed = villagers::ListResidents(snapshot.decrypted, table);
    if (!listed.ok) {
        if (error != nullptr) *error = listed.error;
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_cached_residents = listed.residents;
        m_cached_empty_slots = listed.empty_slots;
        m_cached_digest = snapshot.digest;
        m_cache_valid = true;
        *residents = m_cached_residents;
        *empty_slots = m_cached_empty_slots;
        *digest = m_cached_digest;
    }
    return true;
}

void VillagerService::InvalidateCache() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cache_valid = false;
    m_cached_residents.clear();
    m_cached_empty_slots.clear();
    m_cached_digest.clear();
}

bool VillagerService::Status(const std::string &job_id, VillagerJobView *status,
                             std::string *error) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (job_id.empty() || job_id != m_job.job_id) {
        if (error != nullptr) *error = "resident job is not in this Manager process";
        return false;
    }
    *status = m_job;
    return true;
}

bool VillagerService::Start(FsFileSystem &manager_sd,
                            const std::string &request_id,
                            const std::string &digest,
                            const std::vector<villagers::Replacement> &replacements,
                            VillagerJobView *accepted, std::string *error) {
    if (replacements.empty()) {
        if (error != nullptr) *error = "replacement batch is empty";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_job.active) {
            if (request_id == m_request_id) {
                *accepted = m_job;
                return true;
            }
            if (error != nullptr) *error = "another resident job is active";
            return false;
        }
        if (request_id == m_request_id && !m_job.job_id.empty()) {
            *accepted = m_job;
            return true;
        }
        if (m_thread.joinable()) m_thread.join();
        std::uint32_t random_a = 0, random_b = 0;
        randomGet(&random_a, sizeof(random_a));
        randomGet(&random_b, sizeof(random_b));
        char id[32]{};
        std::snprintf(id, sizeof(id), "rv-%08x%08x", random_a, random_b);
        m_request_id = request_id;
        m_job = {id, "staging", "", true};
        m_manager_sd = &manager_sd;
        *accepted = m_job;
    }
    m_thread = std::thread(&VillagerService::Run, this, request_id, digest,
                           replacements);
    return true;
}

void VillagerService::Run(std::string request_id, std::string expected_digest,
                          std::vector<villagers::Replacement> replacements) {
    (void)request_id;
    std::string error;
    StoredSnapshot snapshot{};
    if (!ReadSnapshot(&snapshot, &error)) {
        SetPhase("rejected", error);
        return;
    }
    if (snapshot.digest != expected_digest) {
        SetPhase("rejected", "save changed after the resident list was read");
        return;
    }
    villagers::Result replaced =
        villagers::ReplaceBatch(snapshot.decrypted, LoadedTemplates(), replacements);
    if (!replaced.ok) {
        SetPhase("rejected", replaced.error);
        return;
    }
    if (!acnh::UpdateMainHashes(&replaced.bytes, &error)) {
        SetPhase("rejected", error);
        return;
    }
    acnh::MainPair encrypted{};
    encrypted.header = snapshot.pair.header;
    const std::vector<std::uint8_t> expected_plain = replaced.bytes;
    encrypted.data = std::move(replaced.bytes);
    const std::uint32_t seed = static_cast<std::uint32_t>(
        std::chrono::high_resolution_clock::now().time_since_epoch().count());
    if (!acnh::EncryptMain(&encrypted, seed, &error)) {
        SetPhase("rejected", error);
        return;
    }

    SetPhase("backing_up");
    OperationResult backup = BackupCurrent(*m_manager_sd, kSaveRoot);
    if (!backup.ok) {
        SetPhase("failed_before_commit", "mandatory backup failed: " + backup.error);
        return;
    }

    InvalidateCache();
    SetPhase("committing");
    FsSaveDataAttribute attr{};
    attr.application_id = 0x01006F8002326000ull;
    attr.save_data_type = FsSaveDataType_Device;
    FsFileSystem save{};
    Result rc = fsOpenSaveDataFileSystem(&save, FsSaveDataSpaceId_User, &attr);
    if (R_FAILED(rc)) {
        char detail[96]{};
        std::snprintf(detail, sizeof(detail), "open save for commit rc=0x%08X",
                      static_cast<unsigned>(rc));
        SetPhase("outcome_unknown", detail);
        return;
    }
    const bool wrote = WriteFile(save, "/mainHeader.dat", encrypted.header, &error) &&
                       WriteFile(save, "/main.dat", encrypted.data, &error);
    rc = wrote ? fsFsCommit(&save) : static_cast<Result>(-1);
    fsFsClose(&save);
    if (!wrote || R_FAILED(rc)) {
        char detail[160]{};
        std::snprintf(detail, sizeof(detail), "commit write=%s rc=0x%08X detail=%s",
                      wrote ? "ok" : "failed", static_cast<unsigned>(rc),
                      error.c_str());
        SetPhase("outcome_unknown", detail);
        return;
    }

    StoredSnapshot verify{};
    if (!ReadSnapshot(&verify, &error)) {
        SetPhase("outcome_unknown", "readback failed: " + error);
        return;
    }
    std::size_t raw_differences = 0;
    std::size_t first_raw = verify.pair.data.size();
    for (std::size_t i = 0; i < verify.pair.data.size() &&
                           i < encrypted.data.size(); ++i) {
        if (verify.pair.data[i] != encrypted.data[i]) {
            if (first_raw == verify.pair.data.size()) first_raw = i;
            ++raw_differences;
        }
    }
    std::size_t header_differences = 0;
    for (std::size_t i = 0; i < verify.pair.header.size() &&
                           i < encrypted.header.size(); ++i) {
        header_differences += verify.pair.header[i] != encrypted.header[i];
    }
    acnh::MainPair verify_pair{};
    verify_pair.header = verify.pair.header;
    verify_pair.data = encrypted.data;
    if (!acnh::DecryptMain(&verify_pair, &error) || verify_pair.data != expected_plain) {
        char detail[256]{};
        std::snprintf(
            detail, sizeof(detail),
            "raw_differences=%zu first_raw=0x%zx header_differences=%zu "
            "raw_sizes=%zu/%zu decrypt=%s",
            raw_differences, first_raw, header_differences,
            verify.pair.data.size(), encrypted.data.size(),
            error.empty() ? "ok" : error.c_str());
        SetPhase("outcome_unknown", detail);
        return;
    }
    InvalidateCache();
    SetPhase("succeeded");
}

}  // namespace acnh_manager::save
