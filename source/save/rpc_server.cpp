#include "save/rpc_server.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <mbedtls/md.h>

#include "net/socket_session.hpp"
#include "log.hpp"
#include "save/archive_metadata.hpp"
#include "save/cbor.hpp"
#include "save/archive_rules.hpp"
#include "save/manager.hpp"
#include "save/staged_upload.hpp"
#include "util/fs_path.hpp"
#include "util/sha256.hpp"
#include "util/time.hpp"

namespace acnh_manager::save {
namespace {

constexpr std::uint16_t kManagerPort = 27491;
constexpr std::uint8_t kProtocolVersion = 3;
constexpr std::uint8_t kMessageResponse = 2;
constexpr std::size_t kFrameHeader = 12;
constexpr std::size_t kMaxFrame = 65536;
constexpr u64 kAcnhTitleId = 0x01006F8002326000ull;

std::string ManagerVersion() {
#ifdef ACNH_APP_VERSION
    return std::string("manager-") + ACNH_APP_VERSION;
#else
    return "manager";
#endif
}

bool ReadAgentLinkKey(FsFileSystem &sd, std::string *key, std::string *error) {
    (void)sd;
    FsSaveDataAttribute attr{};
    attr.application_id = kAcnhTitleId;
    attr.save_data_type = FsSaveDataType_Device;
    FsFileSystem save{};
    Result rc = fsOpenReadOnlySaveDataFileSystem(
        &save, FsSaveDataSpaceId_User, &attr);
    if (R_FAILED(rc)) {
        if (error != nullptr) *error = "Manager RPC: ACNH save is not available";
        return false;
    }
    FsFile file{};
    rc = fsFsOpenFile(&save, "/agent.dat", FsOpenMode_Read, &file);
    if (R_FAILED(rc)) {
        fsFsClose(&save);
        if (error != nullptr) *error = "Manager RPC: Game Agent is not paired on this console";
        return false;
    }
    s64 file_size = 0;
    rc = fsFileGetSize(&file, &file_size);
    if (R_FAILED(rc) || file_size < 8 + 2 + 4 + 32 || file_size > 64 * 1024) {
        fsFileClose(&file);
        fsFsClose(&save);
        if (error != nullptr) *error = "Manager RPC: agent.dat has an invalid size";
        return false;
    }
    std::string bytes(static_cast<std::size_t>(file_size), '\0');
    u64 got = 0;
    rc = fsFileRead(&file, 0, bytes.data(), bytes.size(), FsReadOption_None, &got);
    fsFileClose(&file);
    fsFsClose(&save);
    if (R_FAILED(rc) || got != bytes.size() ||
        std::memcmp(bytes.data(), "ACNHAGNT", 8) != 0) {
        if (error != nullptr) *error = "Manager RPC: agent.dat is invalid";
        return false;
    }
    const auto *p = reinterpret_cast<const unsigned char *>(bytes.data());
    const std::uint32_t length = (static_cast<std::uint32_t>(p[10]) << 24) |
                                 (static_cast<std::uint32_t>(p[11]) << 16) |
                                 (static_cast<std::uint32_t>(p[12]) << 8) |
                                 static_cast<std::uint32_t>(p[13]);
    if (length != bytes.size() - 46) {
        if (error != nullptr) *error = "Manager RPC: agent.dat payload length is invalid";
        return false;
    }
    util::Sha256 hash;
    hash.Update(bytes.data() + 46, length);
    const auto digest = hash.Finish();
    if (std::memcmp(digest.data(), bytes.data() + 14, digest.size()) != 0) {
        if (error != nullptr) *error = "Manager RPC: agent.dat checksum is invalid";
        return false;
    }
    Cbor payload;
    std::string parse_error;
    if (!DecodeCbor(p + 46, length, &payload, &parse_error)) {
        if (error != nullptr) *error = "Manager RPC: agent.dat payload is invalid";
        return false;
    }
    const Cbor *type = payload.Find("type");
    const Cbor *link = payload.Find("persistentLinkKey");
    if (type == nullptr || type->type != Cbor::Type::Text ||
        type->bytes != "acnh-agent-pairing" || link == nullptr ||
        link->type != Cbor::Type::Bytes || link->bytes.size() != 32) {
        if (error != nullptr) *error = "Manager RPC: agent.dat has no usable pairing";
        return false;
    }
    *key = link->bytes;
    return true;
}

bool RecvAll(int fd, void *data, std::size_t size, const std::atomic<bool> &running) {
    auto *out = static_cast<unsigned char *>(data);
    std::size_t done = 0;
    while (done < size && running.load()) {
        pollfd item{fd, POLLIN, 0};
        const int ready = poll(&item, 1, 250);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) return false;
        const ssize_t got = recv(fd, out + done, size - done, 0);
        if (got <= 0) return false;
        done += static_cast<std::size_t>(got);
    }
    return done == size;
}

bool SendAll(int fd, const void *data, std::size_t size,
             const std::atomic<bool> &running) {
    const auto *bytes = static_cast<const unsigned char *>(data);
    std::size_t done = 0;
    while (done < size && running.load()) {
        pollfd item{fd, POLLOUT, 0};
        const int ready = poll(&item, 1, 250);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) return false;
        const ssize_t sent = send(fd, bytes + done, size - done, 0);
        if (sent <= 0) return false;
        done += static_cast<std::size_t>(sent);
    }
    return done == size;
}

bool ConstantEqual(const std::string &a, const unsigned char *b, std::size_t size) {
    if (a.size() != size) return false;
    unsigned char diff = 0;
    for (std::size_t i = 0; i < size; ++i) {
        diff |= static_cast<unsigned char>(a[i]) ^ b[i];
    }
    return diff == 0;
}

std::string Hmac(const std::string &key, const std::string &data) {
    unsigned char out[32]{};
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                    reinterpret_cast<const unsigned char *>(key.data()), key.size(),
                    reinterpret_cast<const unsigned char *>(data.data()), data.size(),
                    out);
    return std::string(reinterpret_cast<const char *>(out), sizeof(out));
}

std::string RandomBytes(std::size_t size) {
    std::string out(size, '\0');
    randomGet(out.data(), out.size());
    return out;
}

Cbor Error(const char *code, const std::string &detail) {
    return Cbor::Map({
        {"ok", Cbor::Bool(false)},
        {"error", Cbor::Text(code)},
        {"detail", Cbor::Text(detail)},
    });
}

Cbor Success(Cbor result) {
    return Cbor::Map({{"ok", Cbor::Bool(true)}, {"result", std::move(result)}});
}

}  // namespace

void RpcServer::Trace(const char *format, ...) {
    if (m_log == nullptr || !m_log->Enabled()) return;
    char text[384]{};
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    m_log->Line("save rpc: %s", text);
}

void RpcServer::ObserveResidentJob() {
    const VillagerJobView job = m_villagers.Current();
    if (job.phase != "succeeded" || job.job_id.empty()) return;
    bool newly_counted = false;
    {
        std::lock_guard<std::mutex> lock(m_state_mutex);
        if (m_counted_resident_job != job.job_id) {
            m_counted_resident_job = job.job_id;
            ++m_save_generation;
            newly_counted = true;
        }
    }
    if (newly_counted) m_villagers.InvalidateCache();
}

bool RpcServer::Start(FsFileSystem &sd, std::string *error) {
    if (m_running.load()) return true;
    if (!ReadAgentLinkKey(sd, &m_link_key, error)) {
        Trace("not started: %s", error != nullptr ? error->c_str() : "credential unavailable");
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(m_state_mutex);
        if (m_instance_id.empty()) {
            std::uint64_t high = 0, low = 0;
            randomGet(&high, sizeof(high));
            randomGet(&low, sizeof(low));
            char id[40]{};
            std::snprintf(id, sizeof(id), "mgr-%016llx%016llx",
                          static_cast<unsigned long long>(high),
                          static_cast<unsigned long long>(low));
            m_instance_id = id;
        }
    }
    m_fs = &sd;
    m_completed.store(0);
    m_running.store(true);
    m_thread = std::thread([this] { Run(); });
    Trace("listening on port %u", static_cast<unsigned>(kManagerPort));
    return true;
}

void RpcServer::Stop() {
    if (m_running.load()) Trace("listener stopping");
    m_running.store(false);
    const int fd = m_listen_fd.exchange(-1);
    if (fd >= 0) {
        shutdown(fd, SHUT_RDWR);
        close(fd);
    }
    if (m_thread.joinable()) m_thread.join();
    m_link_key.assign(m_link_key.size(), '\0');
    m_link_key.clear();
}

void RpcServer::Run() {
    net::SocketSession sockets;
    if (!sockets.Ok()) {
        Trace("socket service unavailable");
        m_running.store(false);
        return;
    }
    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener < 0) {
        Trace("socket() failed");
        m_running.store(false);
        return;
    }
    int yes = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(kManagerPort);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 ||
        listen(listener, 2) != 0) {
        Trace("bind/listen failed errno=%d", errno);
        close(listener);
        m_running.store(false);
        return;
    }
    m_listen_fd.store(listener);

    std::string upload_name;
    std::uint64_t upload_offset = 0;
    std::uint64_t upload_size = 0;
    std::uint64_t upload_log_next = 0;
    std::string upload_received_at;
    std::time_t upload_received_unix = 0;
    std::string upload_original_name;
    StagedUpload staged_upload;
    const auto clear_upload_fields = [&]() {
        upload_name.clear();
        upload_offset = 0;
        upload_size = 0;
        upload_log_next = 0;
        upload_received_at.clear();
        upload_received_unix = 0;
        upload_original_name.clear();
    };
    const auto discard_upload = [&]() {
        staged_upload.Discard();
        clear_upload_fields();
    };
    while (m_running.load()) {
        pollfd item{listener, POLLIN, 0};
        const int ready = poll(&item, 1, 250);
        if (ready <= 0) continue;
        const int client = accept(listener, nullptr, nullptr);
        if (client < 0) continue;
        int nodelay = 1;
        (void)setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
        int receive_buffer = 1024 * 1024;
        (void)setsockopt(client, SOL_SOCKET, SO_RCVBUF, &receive_buffer,
                         sizeof(receive_buffer));
        Trace("client connected");
        const std::string session_id = RandomBytes(16);
        const std::string server_nonce = RandomBytes(32);
        std::uint64_t next_counter = 1;
        while (m_running.load()) {
            std::uint32_t length = 0;
            if (!RecvAll(client, &length, 4, m_running)) break;
            length = ntohl(length);
            if (length < kFrameHeader || length > kMaxFrame) break;
            std::string frame(length, '\0');
            if (!RecvAll(client, frame.data(), frame.size(), m_running)) break;
            if (static_cast<unsigned char>(frame[0]) != kProtocolVersion ||
                static_cast<unsigned char>(frame[1]) != 1) break;
            const std::string request_id = frame.substr(4, 8);
            Cbor request;
            std::string parse_error;
            if (!DecodeCbor(reinterpret_cast<const unsigned char *>(frame.data() + kFrameHeader),
                            frame.size() - kFrameHeader, &request, &parse_error)) {
                Trace("rpc cbor decode rejected method? error=%s bytes=%u",
                      parse_error.c_str(), static_cast<unsigned>(length));
                break;
            }
            const Cbor *method_value = request.Find("method");
            const Cbor *params = request.Find("params");
            if (method_value == nullptr || method_value->type != Cbor::Type::Text ||
                params == nullptr || params->type != Cbor::Type::Map) {
                Trace("rpc envelope rejected");
                break;
            }
            const std::string &method = method_value->bytes;

            bool authenticated = method == "hello" || method == "agent.info" ||
                                 method == "session.challenge";
            if (!authenticated) {
                const Cbor *auth = request.Find("rpcAuth");
                const Cbor *sid = auth != nullptr ? auth->Find("sessionId") : nullptr;
                const Cbor *counter = auth != nullptr ? auth->Find("counter") : nullptr;
                const Cbor *mac = auth != nullptr ? auth->Find("mac") : nullptr;
                if (sid == nullptr || counter == nullptr || mac == nullptr ||
                    sid->type != Cbor::Type::Bytes || sid->bytes != session_id ||
                    counter->type != Cbor::Type::Uint || counter->uint != next_counter ||
                    mac->type != Cbor::Type::Bytes || mac->bytes.size() != 32) {
                    Trace("auth rejected method=%s", method.c_str());
                    break;
                }
                const std::string canonical_params = EncodeCbor(*params);
                util::Sha256 params_hash;
                params_hash.Update(canonical_params.data(), canonical_params.size());
                const auto digest = params_hash.Finish();
                const std::string params_digest(
                    reinterpret_cast<const char *>(digest.data()), digest.size());
                const std::string message =
                    std::string("ACNH-MANAGER-RPC-v1\0", 20) +
                    EncodeCbor(Cbor::Array({
                        Cbor::Uint(1), Cbor::Bytes(session_id),
                        Cbor::Bytes(server_nonce), Cbor::Uint(counter->uint),
                        Cbor::Text(method), Cbor::Bytes(params_digest),
                    }));
                if (!ConstantEqual(Hmac(m_link_key, message),
                                   reinterpret_cast<const unsigned char *>(mac->bytes.data()),
                                   mac->bytes.size())) {
                    Trace("auth mac rejected method=%s counter=%llu",
                          method.c_str(),
                          static_cast<unsigned long long>(counter->uint));
                    break;
                }
                ++next_counter;
                authenticated = true;
            }
            if (!authenticated) break;

            Cbor response;
            if (method == "hello") {
                response = Success(Cbor::Map({
                    {"protocolVersion", Cbor::Uint(kProtocolVersion)},
                    {"maxFrameSize", Cbor::Uint(kMaxFrame)},
                    {"agentVersion", Cbor::Text(ManagerVersion())},
                    {"role", Cbor::Text("manager")},
                }));
            } else if (method == "session.challenge") {
                response = Success(Cbor::Map({
                    {"version", Cbor::Uint(1)},
                    {"sessionId", Cbor::Bytes(session_id)},
                    {"serverNonce", Cbor::Bytes(server_nonce)},
                }));
            } else if (method == "hello" || method == "agent.info" || method == "manager.info") {
                ObserveResidentJob();
                const ManagerSaveState save_state = SaveState();
                response = Success(Cbor::Map({
                    {"agentVersion", Cbor::Text(ManagerVersion())},
                    {"role", Cbor::Text("manager")},
                    {"methods", Cbor::Array({
                        Cbor::Text("manager.info"),
                        Cbor::Text("manager.save.upload.begin"),
                        Cbor::Text("manager.save.upload.part"),
                        Cbor::Text("manager.save.upload.finish"),
                        Cbor::Text("manager.villagers.list"),
                        Cbor::Text("manager.villagers.replace"),
                        Cbor::Text("manager.villagers.status"),
                    })},
                    {"contracts", Cbor::Map({
                        {"manager.save.upload.begin", Cbor::Uint(1)},
                        {"manager.save.upload.part", Cbor::Uint(1)},
                        {"manager.save.upload.finish", Cbor::Uint(1)},
                        {"manager.villagers.list", Cbor::Uint(1)},
                        {"manager.villagers.replace", Cbor::Uint(1)},
                        {"manager.villagers.status", Cbor::Uint(1)},
                    })},
                    {"residentEditing", Cbor::Map({
                        {"gameVersion", Cbor::Text("3.0.3")},
                        {"saveRevision", Cbor::Uint(34)},
                        {"batch", Cbor::Bool(true)},
                        {"forcedBackup", Cbor::Bool(true)},
                    })},
                    {"managerInstanceId", Cbor::Text(save_state.instance_id)},
                    {"saveGeneration", Cbor::Uint(save_state.save_generation)},
                }));
            } else if (method == "manager.villagers.list") {
                ObserveResidentJob();
                const Cbor *refresh = params->Find("refresh");
                if (refresh != nullptr && refresh->type == Cbor::Type::Bool &&
                    refresh->boolean) {
                    m_villagers.InvalidateCache();
                }
                const ManagerSaveState save_state = SaveState();
                std::vector<villagers::Resident> residents;
                std::vector<std::uint8_t> empty_slots;
                std::string digest;
                std::string error;
                if (!m_villagers.List(&residents, &empty_slots, &digest, &error)) {
                    response = Error("REJECTED", error);
                } else {
                    std::vector<Cbor> values;
                    values.reserve(residents.size());
                    for (const villagers::Resident &resident : residents) {
                        values.push_back(Cbor::Map({
                            {"slot", Cbor::Uint(resident.slot)},
                            {"internalId", Cbor::Text(resident.internal_id)},
                        }));
                    }
                    std::vector<Cbor> empty_values;
                    empty_values.reserve(empty_slots.size());
                    for (const std::uint8_t slot : empty_slots)
                        empty_values.push_back(Cbor::Uint(slot));
                    response = Success(Cbor::Map({
                        {"saveDigest", Cbor::Text(digest)},
                        {"residents", Cbor::Array(std::move(values))},
                        {"capacity", Cbor::Uint(villagers::kCapacity)},
                        {"emptySlots", Cbor::Array(std::move(empty_values))},
                        {"managerInstanceId", Cbor::Text(save_state.instance_id)},
                        {"saveGeneration", Cbor::Uint(save_state.save_generation)},
                    }));
                }
            } else if (method == "manager.villagers.replace") {
                Trace("villager replace request received");
                const Cbor *request = params->Find("requestId");
                const Cbor *digest = params->Find("saveDigest");
                const Cbor *changes = params->Find("changes");
                if (request == nullptr || request->type != Cbor::Type::Text ||
                    request->bytes.empty() || request->bytes.size() > 128 ||
                    digest == nullptr || digest->type != Cbor::Type::Text ||
                    digest->bytes.size() != 64 || changes == nullptr ||
                    changes->type != Cbor::Type::Array || changes->array.empty() ||
                    changes->array.size() > villagers::kCapacity) {
                    response = Error("BAD_REQUEST", "invalid resident replacement batch");
                } else {
                    std::vector<villagers::Replacement> parsed;
                    bool valid = true;
                    for (const Cbor &value : changes->array) {
                        const Cbor *slot = value.Find("slot");
                        const Cbor *expected = value.Find("expectedInternalId");
                        const Cbor *target = value.Find("targetInternalId");
                        if (slot == nullptr || slot->type != Cbor::Type::Uint ||
                            slot->uint >= villagers::kCapacity ||
                            expected == nullptr || expected->type != Cbor::Type::Text ||
                            expected->bytes.size() != 5 ||
                            target == nullptr || target->type != Cbor::Type::Text ||
                            target->bytes.size() != 5) {
                            valid = false;
                            break;
                        }
                        parsed.push_back({
                            static_cast<std::uint8_t>(slot->uint),
                            expected->bytes,
                            target->bytes,
                        });
                    }
                    VillagerJobView accepted{};
                    std::string error;
                    if (!valid ||
                        !m_villagers.Start(*m_fs, request->bytes, digest->bytes,
                                           parsed, &accepted, &error)) {
                        const std::string detail =
                            valid ? error : "invalid replacement entry";
                        Trace("villager replace rejected: %s", detail.c_str());
                        response = Error("REJECTED", detail);
                    } else {
                        Trace("villager replace accepted job=%s count=%zu",
                              accepted.job_id.c_str(), parsed.size());
                        response = Success(Cbor::Map({
                            {"jobId", Cbor::Text(accepted.job_id)},
                            {"phase", Cbor::Text(accepted.phase)},
                            {"error", Cbor::Text(accepted.error)},
                        }));
                    }
                }
            } else if (method == "manager.villagers.status") {
                const Cbor *job = params->Find("jobId");
                VillagerJobView status{};
                std::string error;
                if (job == nullptr || job->type != Cbor::Type::Text ||
                    !m_villagers.Status(job->bytes, &status, &error)) {
                    response = Error("NOT_FOUND", job == nullptr ? "jobId is required" : error);
                } else {
                    ObserveResidentJob();
                    response = Success(Cbor::Map({
                        {"jobId", Cbor::Text(status.job_id)},
                        {"phase", Cbor::Text(status.phase)},
                        {"error", Cbor::Text(status.error)},
                        {"active", Cbor::Bool(status.active)},
                    }));
                }
            } else if (method == "manager.save.upload.begin") {
                const Cbor *size = params->Find("size");
                if (size == nullptr || size->type != Cbor::Type::Uint ||
                    size->uint == 0 || size->uint > kMaxArchiveBytes) {
                    response = Error("BAD_REQUEST", "upload size is invalid");
                } else {
                    if (upload_name.empty() || upload_size != size->uint) {
                        discard_upload();
                        const std::time_t now = std::time(nullptr);
                        upload_received_at = util::FormatUnixTimeUtc(now);
                        upload_received_unix = now;
                        std::uint32_t suffix = 0;
                        randomGet(&suffix, sizeof(suffix));
                        upload_name =
                            FormatIncomingArchiveName("rpc", now, suffix);
                        upload_offset = 0;
                        upload_size = size->uint;
                        upload_log_next = 4ull * 1024ull * 1024ull;
                        const std::string part =
                            std::string(kImportRoot) + "/" + upload_name + ".part";
                        std::string storage_error;
                        if (!staged_upload.Begin(*m_fs, part, &storage_error)) {
                            Trace("upload begin failed file=%s error=%s",
                                  upload_name.c_str(), storage_error.c_str());
                            discard_upload();
                            response = Error("STORAGE", "could not create upload staging file");
                        }
                    }
                    if (!upload_name.empty()) {
                        const Cbor *original = params->Find("originalName");
                        const std::string display_name =
                            original != nullptr && original->type == Cbor::Type::Text
                                ? SanitizeArchiveDisplayName(original->bytes)
                                : std::string();
                        if (!display_name.empty()) upload_original_name = display_name;
                        Trace("upload begin size=%llu offset=%llu%s",
                              static_cast<unsigned long long>(upload_size),
                              static_cast<unsigned long long>(upload_offset),
                              upload_offset == 0 ? "" : " (resume)");
                        response = Success(Cbor::Map({
                            {"offset", Cbor::Uint(upload_offset)},
                            {"role", Cbor::Text("manager")},
                        }));
                    }
                }
            } else if (method == "manager.save.upload.part") {
                const Cbor *offset = params->Find("offset");
                const Cbor *data = params->Find("data");
                if (upload_name.empty() || offset == nullptr || data == nullptr ||
                    offset->type != Cbor::Type::Uint || data->type != Cbor::Type::Bytes ||
                    offset->uint != upload_offset || data->bytes.empty() ||
                    data->bytes.size() > kMaxFrame - 128 ||
                    upload_offset + data->bytes.size() > upload_size) {
                    response = Error("BAD_REQUEST", "upload part offset or size is invalid");
                } else {
                    std::string storage_error;
                    if (!staged_upload.Append(offset->uint, data->bytes.data(),
                                              data->bytes.size(), &storage_error)) {
                        Trace("upload part failed offset=%llu size=%zu error=%s",
                              static_cast<unsigned long long>(upload_offset),
                              data->bytes.size(), storage_error.c_str());
                        response = Error("STORAGE", "could not store upload part");
                    } else {
                        upload_offset += data->bytes.size();
                        if (upload_offset >= upload_log_next ||
                            upload_offset == upload_size) {
                            Trace("upload progress offset=%llu/%llu",
                                  static_cast<unsigned long long>(upload_offset),
                                  static_cast<unsigned long long>(upload_size));
                            while (upload_log_next <= upload_offset) {
                                upload_log_next += 4ull * 1024ull * 1024ull;
                            }
                        }
                        response = Success(Cbor::Map({{"offset", Cbor::Uint(upload_offset)}}));
                    }
                }
            } else if (method == "manager.save.upload.finish") {
                if (upload_name.empty() || upload_offset != upload_size) {
                    Trace("upload finish rejected: offset=%llu size=%llu",
                          static_cast<unsigned long long>(upload_offset),
                          static_cast<unsigned long long>(upload_size));
                    response = Error("INCOMPLETE", "upload is incomplete");
                } else {
                    const std::string part = std::string(kImportRoot) + "/" + upload_name + ".part";
                    const std::string final = std::string(kImportRoot) + "/" + upload_name;
                    std::string storage_error;
                    if (!staged_upload.Finish(&storage_error)) {
                        Trace("upload finish failed file=%s error=%s",
                              upload_name.c_str(), storage_error.c_str());
                        response = Error("STORAGE", "could not finish upload staging file");
                        discard_upload();
                        goto request_handled;
                    }
                    const OperationResult checked = ValidateArchive(*m_fs, part);
                    if (!checked.ok) {
                        Trace("upload validation failed file=%s error=%s",
                              upload_name.c_str(), checked.error.c_str());
                        response = Error("INVALID_ARCHIVE", checked.error);
                        discard_upload();
                    } else {
                        std::string metadata_error;
                        const std::string comment =
                            IncomingArchiveComment(upload_original_name, upload_received_at,
                                                   upload_received_unix, "miniapp");
                        if (!comment.empty() &&
                            !SetArchiveComment(*m_fs, part, comment, &metadata_error)) {
                            Trace("upload metadata failed file=%s error=%s",
                                  upload_name.c_str(), metadata_error.c_str());
                            response = Error("STORAGE", "could not store save package metadata");
                            discard_upload();
                            goto request_handled;
                        }
                        const OperationResult final_check = ValidateArchive(*m_fs, part);
                        if (!final_check.ok) {
                            Trace("upload final validation failed file=%s error=%s",
                                  upload_name.c_str(), final_check.error.c_str());
                            response = Error("INVALID_ARCHIVE", final_check.error);
                            discard_upload();
                            goto request_handled;
                        }
                        {
                        const util::FsPath from(part), to(final);
                        Result rc = fsFsRenameFile(m_fs, from.c_str(), to.c_str());
                        if (R_SUCCEEDED(rc)) rc = fsFsCommit(m_fs);
                        if (R_FAILED(rc)) {
                            Trace("upload finalize failed file=%s rc=0x%08X",
                                  upload_name.c_str(), static_cast<unsigned>(rc));
                            response = Error("STORAGE", "could not finish upload");
                            discard_upload();
                        } else {
                            Trace("upload finished file=%s bytes=%llu files=%u",
                                  upload_name.c_str(),
                                  static_cast<unsigned long long>(upload_size),
                                  final_check.files);
                            response = Success(Cbor::Map({
                                {"bytes", Cbor::Uint(upload_size)},
                                {"complete", Cbor::Bool(true)},
                            }));
                            staged_upload.Release();
                            clear_upload_fields();
                            ++m_completed;
                        }
                        }
                    }
                }
            } else {
                Trace("unsupported method=%s", method.c_str());
                response = Error("METHOD_NOT_SUPPORTED", method);
            }
request_handled:

            const std::string payload = EncodeCbor(response);
            const std::uint32_t body_size =
                static_cast<std::uint32_t>(kFrameHeader + payload.size());
            std::string response_frame;
            response_frame.reserve(4 + body_size);
            const std::uint32_t be = htonl(body_size);
            response_frame.append(reinterpret_cast<const char *>(&be), 4);
            response_frame.push_back(static_cast<char>(kProtocolVersion));
            response_frame.push_back(static_cast<char>(kMessageResponse));
            response_frame.push_back(0);
            response_frame.push_back(0);
            response_frame.append(request_id);
            response_frame.append(payload);
            if (!SendAll(client, response_frame.data(), response_frame.size(), m_running)) {
                Trace("response send failed method=%s", method.c_str());
                break;
            }
        }
        Trace("client disconnected");
        close(client);
    }
    const int fd = m_listen_fd.exchange(-1);
    if (fd >= 0) close(fd);
    m_running.store(false);
}

}  // namespace acnh_manager::save
