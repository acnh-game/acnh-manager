#pragma once

#include <switch.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

#include "save/villager_service.hpp"

namespace acnh_manager {
class Log;
}

namespace acnh_manager::save {

struct ManagerSaveState {
    std::string instance_id;
    std::uint64_t save_generation{0};
};

/* Short-lived Manager RPC endpoint.  It shares the Switch identity and
   persistentLinkKey already stored in agent.dat, but speaks only the
   Manager authentication domain and manager.* methods. */
class RpcServer {
public:
    RpcServer() = default;
    ~RpcServer() { Stop(); }
    RpcServer(const RpcServer &) = delete;
    RpcServer &operator=(const RpcServer &) = delete;

    bool Start(FsFileSystem &sd, std::string *error);
    void Stop();
    bool Listening() const { return m_running.load(); }
    VillagerJobView ResidentJob() { return m_villagers.Current(); }
    ManagerSaveState SaveState() {
        std::lock_guard<std::mutex> lock(m_state_mutex);
        return {m_instance_id, m_save_generation};
    }
    void InvalidateSaveState() {
        {
            std::lock_guard<std::mutex> lock(m_state_mutex);
            ++m_save_generation;
        }
        m_villagers.InvalidateCache();
    }
    std::uint64_t CompletedUploads() const { return m_completed.load(); }
    void SetLog(acnh_manager::Log *log) {
        m_log = log;
        m_villagers.SetLog(log);
    }

private:
    void Run();
    void ObserveResidentJob();
    void Trace(const char *format, ...);
    FsFileSystem *m_fs{nullptr};
    std::thread m_thread{};
    std::atomic<bool> m_running{false};
    std::atomic<int> m_listen_fd{-1};
    std::atomic<std::uint64_t> m_completed{0};
    std::string m_link_key{};
    acnh_manager::Log *m_log{nullptr};
    VillagerService m_villagers;
    std::mutex m_state_mutex;
    std::string m_instance_id;
    std::uint64_t m_save_generation{0};
    std::string m_counted_resident_job;
};

}  // namespace acnh_manager::save
