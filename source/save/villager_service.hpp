#pragma once

#include <switch.h>

#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "save/villagers.hpp"

namespace acnh_manager { class Log; }

namespace acnh_manager::save {

struct VillagerJobView {
    std::string job_id;
    std::string phase;
    std::string error;
    bool active{false};
};

/*
 * One in-memory offline resident job.  There is intentionally no queue,
 * persistent journal, retry, rollback, or recovery path.
 */
class VillagerService {
public:
    VillagerService() = default;
    ~VillagerService();
    VillagerService(const VillagerService &) = delete;
    VillagerService &operator=(const VillagerService &) = delete;

    bool List(std::vector<villagers::Resident> *residents,
              std::vector<std::uint8_t> *empty_slots, std::string *digest,
              std::string *error);
    bool Start(FsFileSystem &manager_sd, const std::string &request_id,
               const std::string &digest,
               const std::vector<villagers::Replacement> &replacements,
               VillagerJobView *accepted, std::string *error);
    bool Status(const std::string &job_id, VillagerJobView *status,
                std::string *error);
    VillagerJobView Current();
    bool Busy();
    void InvalidateCache();
    void SetLog(acnh_manager::Log *log) { m_log = log; }

private:
    void Run(std::string request_id, std::string expected_digest,
             std::vector<villagers::Replacement> replacements);
    void SetPhase(const std::string &phase, const std::string &error = {});

    FsFileSystem *m_manager_sd{nullptr};
    std::mutex m_mutex;
    std::thread m_thread;
    VillagerJobView m_job;
    std::string m_request_id;
    acnh_manager::Log *m_log{nullptr};
    bool m_cache_valid{false};
    std::vector<villagers::Resident> m_cached_residents;
    std::vector<std::uint8_t> m_cached_empty_slots;
    std::string m_cached_digest;
};

}  // namespace acnh_manager::save
