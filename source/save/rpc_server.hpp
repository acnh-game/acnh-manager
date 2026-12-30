#pragma once

#include <switch.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

namespace acnh_manager {
class Log;
}

namespace acnh_manager::save {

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
    std::uint64_t CompletedUploads() const { return m_completed.load(); }
    void SetLog(acnh_manager::Log *log) { m_log = log; }

private:
    void Run();
    void Trace(const char *format, ...);
    FsFileSystem *m_fs{nullptr};
    std::thread m_thread{};
    std::atomic<bool> m_running{false};
    std::atomic<int> m_listen_fd{-1};
    std::atomic<std::uint64_t> m_completed{0};
    std::string m_link_key{};
    acnh_manager::Log *m_log{nullptr};
};

}  // namespace acnh_manager::save
