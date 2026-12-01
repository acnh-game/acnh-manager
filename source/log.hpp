#pragma once

#include <switch.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>

#include "util/fs_path.hpp"

namespace acnh_manager {

/* Whether this run writes the log.

   Each line is one open -> write -> flush -> close per sink, and the file handle is deliberately
   not kept open (an open handle makes the card answer "Device or resource busy" to FTP, which is
   how this project reads log.txt while the app runs).  That discipline has a price: the lines of
   one startup, measured on hardware (2026-10-16), cost about 2.2 s -- most of the black screen
   before the first frame.  So writing it is a switch, and the switch is a *runtime* one:

     * a **development build always writes it** -- the probes, the timing lines and every
       diagnostic of the development loop exist nowhere else;
     * a **release build writes it only when the card carries `log-on`** (the file's existence is
       the whole protocol, like the other switch files), so a shipped binary can be debugged on a
       console without rebuilding it, and by default nobody pays 2.2 s for a log nobody reads.

   Startup uses LogWanted() to choose the initial state.  The log viewer can then toggle the same
   sinks at runtime through SetEnabled(): enabling appends from that point onward, while disabling
   closes the sinks immediately.  Startup lines before a later toggle cannot be reconstructed. */
#ifndef ACNH_DEV_AIDS
#define ACNH_DEV_AIDS 0
#endif

/* The switch file: present = a release build writes its log this run.  Named without the `dev-`
   prefix the development switches use, because a *release* build honours this one. */
inline constexpr const char *kLogSwitchPath = "/switch/ACNH-Manager/log-on";

/* The initial state used by main: a development build always enables logging, while a release
   build starts enabled only when `log-on` sits on the card.  The log viewer may enable or disable
   it later at runtime without a restart.  Only the marker's existence matters, never its
   contents -- the same protocol as the other switch files. */
inline bool LogWanted(FsFileSystem &sd) {
#if ACNH_DEV_AIDS
    (void)sd;
    return true;
#else
    FsFile flag{};
    const util::FsPath path(kLogSwitchPath);
    if (R_FAILED(fsFsOpenFile(&sd, path.c_str(), FsOpenMode_Read, &flag))) {
        return false;
    }
    fsFileClose(&flag);
    return true;
#endif
}

/* Line-based log file on the SD card.  Uses the fs* API directly, no devoptab mount.

   Three rules matter:
   1. **every line is opened -> written -> flushed -> closed**: that keeps the log readable
      over FTP while the app runs (an open handle makes fs answer "Device or resource
      busy") and loses nothing if we crash.  The one exception is a *burst* (Block /
      BeginBurst below), where a group of lines that belong to one action shares a single
      handle -- that discipline costs ~37 ms per line on this card, measured 2026-10-16, so
      a burst is the difference between 2.2 s and 0.16 s for the sixty lines of the startup
      report, and a burst is short by construction (it ends with the action's last line);
   2. fs cannot write past EOF, so the file is grown to the target length first (SetSize),
      exactly like Sphaira's write_entire_file;
   3. **every path handed to fs goes through util::FsPath first**: fs declares `FS_MAX_PATH`
      bytes for a path no matter how long it is, so the buffer has to be ours and cover that
      whole window (`source/util/fs_path.hpp`, `docs/architecture.md` section 4.2).  That is
      why the sink keeps its own path buffer instead of remembering the caller's pointer. */
class Log {
public:
    /* `truncate` = true: recreate the file (this run's log); false: append (kept across runs).
       `wanted` comes from LogWanted() and is passed in explicitly at every call site: a default
       here would let a release build start writing a log nobody asked for. */
    Result Open(FsFileSystem &sd, const char *path, bool truncate, bool wanted) {
        if (m_sink_count >= kMaxSinks || path == nullptr) {
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        }
        const util::FsPath arg(path);
        Sink &sink = m_sinks[m_sink_count];
        sink.sd = &sd;
        std::snprintf(sink.path, sizeof(sink.path), "%s", arg.c_str());
        if (!wanted) {
            /* Keep the sink description so the UI can enable logging at runtime.  No file is
               created or truncated until it is enabled. */
            sink.offset = 0;
            sink.open = false;
            ++m_sink_count;
            return 0;
        }
        if (truncate) {
            fsFsDeleteFile(&sd, arg.c_str());
        }
        const Result rc = fsFsCreateFile(&sd, arg.c_str(), 0, 0);
        if (R_FAILED(rc) && rc != 0x00000402) { /* 402 = PathAlreadyExists */
            std::printf("log: create %s failed rc=0x%08X\n", arg.c_str(), rc);
            return rc;
        }
        s64 size = 0;
        FsFile file{};
        if (R_SUCCEEDED(fsFsOpenFile(&sd, arg.c_str(), FsOpenMode_Read, &file))) {
            fsFileGetSize(&file, &size);
            fsFileClose(&file);
        }
        sink.offset = size;
        sink.open = true;
        ++m_sink_count;
        return 0;
    }

    ~Log() { Close(); }

    bool Enabled() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const Sink &sink : m_sinks) {
            if (sink.open) {
                return true;
            }
        }
        return false;
    }

    /* Runtime switch used by the log viewer.  Enabling appends to an existing file instead of
       truncating it; disabling closes every sink without forgetting its path. */
    Result SetEnabled(bool enabled) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_sink_count == 0) {
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        }
        if (!enabled) {
            for (Sink &sink : m_sinks) {
                sink.open = false;
            }
            return 0;
        }
        for (Sink &sink : m_sinks) {
            if (sink.open) {
                continue;
            }
            const Result rc = fsFsCreateFile(
                sink.sd, sink.path, 0, 0);
            if (R_FAILED(rc) && rc != 0x00000402) {
                return rc;
            }
            s64 size = 0;
            FsFile file{};
            if (R_SUCCEEDED(fsFsOpenFile(
                    sink.sd, sink.path, FsOpenMode_Read, &file))) {
                fsFileGetSize(&file, &size);
                fsFileClose(&file);
            }
            sink.offset = size;
            sink.failed = false;
            sink.open = true;
        }
        return 0;
    }

    /* The handle is never kept open; this only marks the end. */
    void Close() {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (Sink &sink : m_sinks) {
            sink.open = false;
        }
    }

    /* The write path flushes and closes per line, so nothing to do here; kept for API
       symmetry. */
    void Sync() {}

    void Line(const char *fmt, ...) __attribute__((format(printf, 2, 3))) {
        char buf[512];
        va_list ap;
        va_start(ap, fmt);
        int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        if (n < 0) {
            return;
        }
        if (n > static_cast<int>(sizeof(buf)) - 2) {
            n = static_cast<int>(sizeof(buf)) - 2;
        }
        buf[n++] = '\n';
        buf[n] = '\0';
        /* Inside a burst this line is text, not a write (see BeginBurst).  The check and the append
           are one critical section: the burst can be ended by another thread, and a line that fell
           between the two would be written twice or lost. */
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_burst_open) {
                m_burst += buf;
                return;
            }
        }
        /* One writer at a time: the update-check thread and this one both log, and two writers
           sharing a sink's offset would interleave their lines (the burst below makes that more
           likely, not less).  The card is under the lock for the duration of one write. */
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (Sink &sink : m_sinks) {
                Write(sink, buf, static_cast<u64>(n));
            }
        }
        if (m_echo) {
            std::printf("%s", buf);
        }
    }

    /* Turn console echo off (the report carries non-ASCII text and the console font is
       ASCII only). */
    void SetEcho(bool on) { m_echo = on; }

    /* Many lines in one write, for a burst whose text is already formatted (one line per '\n').
       This exists because a burst is what the per-line discipline is worst at: every Line() is one
       open -> SetSize -> write -> flush -> close **per sink**, measured at ~37 ms per line on this
       card, so the environment block's ~60 lines cost 2.2 s when they go out one at a time -- and
       that landed as a UI frozen for two seconds right after the first frame was painted (the
       screens are up, the loop has not been reached).  Same lines, same discipline, one handle. */
    void Block(std::string_view text) {
        if (text.empty()) {
            return;
        }
        std::string owned(text);
        if (owned.back() != '\n') {
            owned += '\n';
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (Sink &sink : m_sinks) {
                Write(sink, owned.data(), static_cast<u64>(owned.size()));
            }
        }
        if (m_echo) {
            std::printf("%s", owned.c_str());
        }
    }

    /* A burst: lines that belong together, collected and written as one block when it ends.  The
       startup walk (`App::Collect`) is the reason this exists -- its ~48 lines cost 1.5 s of the
       black screen when each one went to the card on its own, measured 2026-10-16.  Lines from
       another thread land in the same buffer, so a burst must stay short: everything it swallows is
       written when it ends, which is also the only moment it is lost (a crash inside a burst). */
    void BeginBurst() {
        std::lock_guard<std::mutex> lock(m_mutex);
        bool any_open = false;
        for (const Sink &sink : m_sinks) {
            any_open = any_open || sink.open;
        }
        if (!any_open) {
            return; /* nothing is being written in this run: do not even buffer the lines */
        }
        if (m_burst_depth == 0) {
            m_burst.clear();
        }
        ++m_burst_depth;
        m_burst_open = true;
    }

    void EndBurst() {
        std::string text;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_burst_open) {
                return;
            }
            if (--m_burst_depth > 0) {
                return; /* a nested burst ends, the outer one keeps collecting */
            }
            m_burst_open = false;
            text.swap(m_burst);
        }
        Block(text);
    }

private:
    static constexpr size_t kMaxSinks = 2;

    /* Guards `m_burst` only: the card is written outside the lock, so a burst cannot make another
       thread wait on I/O. */
    mutable std::mutex m_mutex;
    std::string m_burst;
    bool m_burst_open{false};
    /* Bursts nest (a package read can start inside a walk): the outermost one owns the buffer. */
    int m_burst_depth{0};

    struct Sink {
        FsFileSystem *sd{nullptr};
        /* Named, asserted, and big enough on purpose: this array is handed to fs* as a path, so
           it owes the whole `FS_MAX_PATH` window on its own (see rule 3 above).  It used to be
           128 bytes, which left the declared window running past the end of the array. */
        static constexpr size_t kPathBufferSize = util::FsPath::kBufferSize;
        static_assert(kPathBufferSize >= FS_MAX_PATH,
                      "the sink's path buffer must cover the whole FS_MAX_PATH IPC window");
        char path[kPathBufferSize]{};
        s64 offset{0};
        bool open{false};
        bool failed{false};
    };

    void Write(Sink &sink, const char *data, u64 size) {
        if (!sink.open || sink.sd == nullptr || sink.path[0] == '\0' || size == 0) {
            return;
        }
        FsFile file{};
        Result rc = fsFsOpenFile(sink.sd, sink.path, FsOpenMode_Write | FsOpenMode_Append, &file);
        if (R_FAILED(rc)) {
            if (!sink.failed) {
                sink.failed = true;
                std::printf("log: open %s failed rc=0x%08X\n", sink.path, rc);
            }
            return;
        }
        const s64 end = sink.offset + static_cast<s64>(size);
        rc = fsFileSetSize(&file, end);
        if (R_SUCCEEDED(rc)) {
            rc = fsFileWrite(&file, sink.offset, data, size, FsWriteOption_Flush);
        }
        if (R_SUCCEEDED(rc)) {
            rc = fsFileFlush(&file);
        }
        fsFileClose(&file);
        if (R_FAILED(rc)) {
            if (!sink.failed) {
                sink.failed = true;
                std::printf("log: write %s failed rc=0x%08X\n", sink.path, rc);
            }
            return;
        }
        sink.offset = end;
    }

    Sink m_sinks[kMaxSinks]{};
    size_t m_sink_count{0};
    bool m_echo{true};
};


/* A burst as a scoped object: everything logged between construction and destruction goes to the
   card in one write (see Log::BeginBurst).  RAII on purpose -- the two places that use it
   (`App::Collect` and `GameInstall::Prepare`) both have early returns, and a burst left open would
   swallow every later line of the session.  A null log means "logging is off", and the guard then
   does nothing at all. */
class LogBurst {
public:
    explicit LogBurst(Log *log) : m_log(log) {
        if (m_log != nullptr) {
            m_log->BeginBurst();
        }
    }
    ~LogBurst() {
        if (m_log != nullptr) {
            m_log->EndBurst();
        }
    }
    LogBurst(const LogBurst &) = delete;
    LogBurst &operator=(const LogBurst &) = delete;

private:
    Log *m_log;
};

}  // namespace acnh_manager
