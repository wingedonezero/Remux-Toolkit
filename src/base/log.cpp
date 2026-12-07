#include "base/log.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <thread>
#include <tuple>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/common_interface_defs.h>
#endif

namespace rtk {

namespace {

struct State {
    std::mutex mutex;
    LogSink sink;
    bool verbose = false;
    bool in_command = false;
    int job_fd = -1;
    int debug_fd = -1;
    std::vector<std::string> early; // app log lines from before the file was open
    std::thread stderr_reader;
};

State &state() {
    static State s;
    return s;
}

// Read inside signal handlers, so not behind the mutex.
std::atomic<int> g_app_fd{-1};
std::atomic<int> g_terminal_fd{STDERR_FILENO}; // the real error stream, also while it is captured
std::atomic<int> g_capture_fd{-1};             // the reading end of the pipe the stream goes into

void write_all(int fd, std::string_view text) {
    while (!text.empty()) {
        ssize_t n = ::write(fd, text.data(), text.size());
        if (n < 0) {
            if (errno == EINTR) continue;
            return; // a log that cannot be written must not take the program down
        }
        text.remove_prefix(static_cast<size_t>(n));
    }
}

std::string plain(const LogLine &line) {
    std::string out;
    if (line.heading) out += "\n=== ";
    if (line.level == LogLevel::Error) out += "ERROR: ";
    if (line.level == LogLevel::Warning) out += "WARNING: ";
    if (!line.source.empty()) out += "[" + line.source + "] ";
    out += line.text;
    if (line.code != Msg::None) out += std::format(" (#{})", number(line.code));
    if (line.heading) out += " ===";
    out += '\n';
    return out;
}

// The time here, not UTC: the log is read beside a clock on the wall.
std::chrono::zoned_seconds now_here() {
    return {std::chrono::current_zone(), std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now())};
}

std::string timestamp() {
    return std::format("{:%Y-%m-%d %H:%M:%S} ", now_here());
}
std::string clock() {
    return std::format("[{:%H:%M:%S}] ", now_here());
}

void to_terminal(const LogLine &line, bool verbose) {
    if (line.level == LogLevel::Detail && !verbose) return;
    const int fd = g_terminal_fd.load();
    static const bool colour = ::isatty(fd) == 1;
    std::string text = plain(line);
    if (colour) {
        const char *code = line.level == LogLevel::Error     ? "\033[31m"
                           : line.level == LogLevel::Warning ? "\033[33m"
                           : line.level == LogLevel::Ok      ? "\033[32m"
                           : line.level == LogLevel::Detail  ? "\033[2m"
                                                             : "";
        if (*code) {
            text.pop_back();
            text = std::string(code) + text + "\033[0m\n";
        }
    }
    write_all(fd, text);
}

Result<int> open_append(const std::string &path, bool fresh = false) {
    int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | (fresh ? O_TRUNC : 0), 0644);
    if (fd < 0) return fail(Msg::None, std::format("cannot open log file {}: {}", path, std::strerror(errno)));
    return fd;
}

void close_fd(int &fd) {
    if (fd >= 0) ::close(fd);
    fd = -1;
}

void set_app_fd(int fd) {
    const int old = g_app_fd.exchange(fd);
    if (old >= 0) ::close(old);
}

// Is this line the app's business? (see the header)
bool for_app_log(const LogLine &line, bool in_command) {
    if (line.level == LogLevel::Detail) return false;
    return !in_command || line.level == LogLevel::Error || line.level == LogLevel::Warning || !line.source.empty();
}

// terminal: false for a line the terminal already has (it was read off the
// terminal's own stream).
void deliver(const LogLine &line, bool terminal) {
    LogSink sink;
    {
        std::lock_guard lock(state().mutex);
        State &s = state();
        std::string text = plain(line);
        const bool detail = line.level == LogLevel::Detail;
        if (for_app_log(line, s.in_command)) {
            if (const int app = g_app_fd.load(); app >= 0) {
                write_all(app, timestamp() + text);
            } else if (s.early.size() < 500) {
                s.early.push_back(timestamp() + text);
            }
        }
        // a job's log says when, to the second, as the Python app's does for most of its lines
        if (s.job_fd >= 0 && !detail) write_all(s.job_fd, clock() + text);
        if (s.debug_fd >= 0) write_all(s.debug_fd, clock() + text);
        if (!s.sink) {
            if (terminal) to_terminal(line, s.verbose);
            return;
        }
        sink = s.sink;
    }
    // Called outside the lock: a sink may log.
    sink(line);
}

// The reading end of the captured stream, until its other end is closed:
// every piece goes to the terminal as it is, and every whole line becomes
// a log line.
void read_captured(int fd) {
    std::string pending;
    char buffer[4096];
    for (;;) {
        pollfd waiting{fd, POLLIN, 0};
        if (::poll(&waiting, 1, -1) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        const ssize_t n = ::read(fd, buffer, sizeof buffer);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            break;
        }
        if (n == 0) break;
        write_all(g_terminal_fd.load(), std::string_view(buffer, static_cast<size_t>(n)));
        pending.append(buffer, static_cast<size_t>(n));
        for (size_t end; (end = pending.find('\n')) != std::string::npos; pending.erase(0, end + 1)) {
            std::string text = pending.substr(0, end);
            if (!text.empty() && text.back() == '\r') text.pop_back();
            if (!text.empty()) deliver({LogLevel::Warning, Msg::None, "stderr", std::move(text), false}, false);
        }
    }
    if (!pending.empty()) deliver({LogLevel::Warning, Msg::None, "stderr", std::move(pending), false}, false);
}

} // namespace

std::string_view level_name(LogLevel level) {
    switch (level) {
    case LogLevel::Error: return "error";
    case LogLevel::Warning: return "warning";
    case LogLevel::Ok: return "ok";
    case LogLevel::Info: return "info";
    case LogLevel::Detail: return "detail";
    }
    return "info";
}

void log_set_sink(LogSink sink) {
    std::lock_guard lock(state().mutex);
    state().sink = std::move(sink);
}

void log_in_command(bool running) {
    std::lock_guard lock(state().mutex);
    state().in_command = running;
}

void log_set_verbose(bool verbose) {
    std::lock_guard lock(state().mutex);
    state().verbose = verbose;
}

Result<void> log_open_app_file(const std::string &path, long long limit, int keep) {
    struct stat st{};
    if (::stat(path.c_str(), &st) == 0 && st.st_size > limit) {
        // .2 becomes .3, .1 becomes .2, the file becomes .1; what was the oldest is written over
        for (int n = keep; n >= 1; --n) {
            const std::string from = n == 1 ? path : std::format("{}.{}", path, n - 1);
            const std::string to = std::format("{}.{}", path, n);
            ::rename(from.c_str(), to.c_str());
        }
        if (keep < 1) ::unlink(path.c_str());
    }
    auto fd = open_append(path);
    if (!fd) return std::unexpected(fd.error());
    set_app_fd(*fd);
    return {};
}

Result<std::string> log_open_session_file(const std::string &folder, const std::string &name, int keep) {
    namespace fs = std::filesystem;
    // The files of this program, each as its time and its number among the
    // starts of one second (the first has none): "<name>_<date>_<time>[_<n>].log".
    struct Old {
        std::string stamp;
        int number = 1;
        std::string file;
        bool operator<(const Old &other) const { return std::tie(stamp, number) < std::tie(other.stamp, other.number); }
    };
    const size_t stamp_size = std::string_view("2026-12-02_00-00-00").size();
    std::vector<Old> files;
    std::error_code ec;
    for (const fs::directory_entry &entry : fs::directory_iterator(folder, ec)) {
        const std::string file = entry.path().filename().string();
        if (!file.starts_with(name + "_") || !file.ends_with(".log")) continue;
        const std::string_view rest = std::string_view(file).substr(name.size() + 1, file.size() - name.size() - 1 - 4);
        if (rest.size() < stamp_size) continue;
        Old old{std::string(rest.substr(0, stamp_size)), 1, file};
        if (rest.size() > stamp_size) {
            const std::string_view number = rest.substr(stamp_size);
            int value = 0;
            if (number.size() < 2 || number[0] != '_' ||
                std::from_chars(number.data() + 1, number.data() + number.size(), value).ptr !=
                    number.data() + number.size() ||
                value < 2)
                continue; // not a name this function gives
            old.number = value;
        }
        files.push_back(std::move(old));
    }
    std::sort(files.begin(), files.end());

    // A start in a second that already has one gets the next number, also
    // when earlier ones of that second are gone: a newer file never sorts
    // before an older one.
    Old mine{std::format("{:%Y-%m-%d_%H-%M-%S}", now_here()), 1, {}};
    for (const Old &old : files)
        if (old.stamp == mine.stamp) mine.number = std::max(mine.number, old.number + 1);
    int fd = -1;
    for (;; ++mine.number) {
        mine.file = mine.number == 1 ? std::format("{}_{}.log", name, mine.stamp)
                                     : std::format("{}_{}_{}.log", name, mine.stamp, mine.number);
        fd = ::open((folder + "/" + mine.file).c_str(), O_WRONLY | O_CREAT | O_EXCL | O_APPEND | O_CLOEXEC, 0644);
        if (fd >= 0) break;
        if (errno != EEXIST || mine.number > 100000)
            return fail(Msg::None,
                        std::format("cannot open log file {}/{}: {}", folder, mine.file, std::strerror(errno)));
    }
    set_app_fd(fd);

    // the older files go, all but the newest (this one among them)
    files.push_back(mine);
    std::sort(files.begin(), files.end());
    for (size_t i = 0; i + static_cast<size_t>(std::max(keep, 1)) < files.size(); ++i)
        fs::remove(fs::path(folder) / files[i].file, ec);
    return folder + "/" + mine.file;
}

Result<void> log_open_job_files(const std::string &path, const std::string &debug_path, bool fresh) {
    auto job = open_append(path, fresh);
    if (!job) return std::unexpected(job.error());
    int debug = -1;
    if (!debug_path.empty()) {
        auto d = open_append(debug_path, fresh);
        if (!d) {
            ::close(*job);
            return std::unexpected(d.error());
        }
        debug = *d;
    }
    std::lock_guard lock(state().mutex);
    close_fd(state().job_fd);
    close_fd(state().debug_fd);
    state().job_fd = *job;
    state().debug_fd = debug;
    return {};
}

void log_close_job_files() {
    std::lock_guard lock(state().mutex);
    close_fd(state().job_fd);
    close_fd(state().debug_fd);
}

int log_app_fd() {
    return g_app_fd.load();
}
int log_terminal_fd() {
    return g_terminal_fd.load();
}

void log_line(LogLine line) {
    deliver(line, true);
}

void log_app_line(const std::string &text) {
    std::lock_guard lock(state().mutex);
    if (const int app = g_app_fd.load(); app >= 0) write_all(app, timestamp() + text + "\n");
}

void log_app_ready() {
    std::lock_guard lock(state().mutex);
    const int app = g_app_fd.load();
    if (app < 0) return;
    for (const std::string &line : state().early) write_all(app, line);
    state().early.clear();
}

void log_job_line(const std::string &text) {
    std::lock_guard lock(state().mutex);
    if (state().job_fd >= 0) write_all(state().job_fd, clock() + text + "\n");
    if (state().debug_fd >= 0) write_all(state().debug_fd, clock() + text + "\n");
}

void log_error(const Error &error) {
    log_line({LogLevel::Error, error.code, {}, error.text, false});
}

Result<void> log_capture_stderr() {
    std::lock_guard lock(state().mutex);
    if (g_capture_fd.load() >= 0) return {};
    int ends[2];
    if (::pipe2(ends, O_CLOEXEC) != 0)
        return fail(Msg::None, std::format("the terminal's error stream cannot be captured: {}", std::strerror(errno)));
    const int terminal = ::fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 3);
    if (terminal < 0 || ::dup2(ends[1], STDERR_FILENO) < 0) {
        const int error = errno;
        ::close(ends[0]);
        ::close(ends[1]);
        if (terminal >= 0) ::close(terminal);
        return fail(Msg::None, std::format("the terminal's error stream cannot be captured: {}", std::strerror(error)));
    }
    ::close(ends[1]); // the stream itself is the writing end now
    ::fcntl(ends[0], F_SETFL, O_NONBLOCK);
    g_terminal_fd.store(terminal);
    g_capture_fd.store(ends[0]);
    state().stderr_reader = std::thread(read_captured, ends[0]);
#if defined(__SANITIZE_ADDRESS__)
    // a sanitizer's report is written to the stream and the program ends at once
    __sanitizer_set_death_callback(log_drain_stderr);
#endif
    return {};
}

void log_release_stderr() {
    std::thread reader;
    int terminal = -1;
    {
        std::lock_guard lock(state().mutex);
        if (g_capture_fd.load() < 0) return;
        terminal = g_terminal_fd.load();
        std::fflush(stderr);
        // the stream is the terminal again: the pipe's writing end closes, the reader reads what is left and ends
        ::dup2(terminal, STDERR_FILENO);
        reader = std::move(state().stderr_reader);
    }
    if (reader.joinable()) reader.join();
    std::lock_guard lock(state().mutex);
    ::close(g_capture_fd.exchange(-1));
    g_terminal_fd.store(STDERR_FILENO);
    ::close(terminal);
}

void log_drain_stderr() {
    const int fd = g_capture_fd.load();
    if (fd < 0) return;
    const int terminal = g_terminal_fd.load(), app = g_app_fd.load();
    char buffer[4096];
    for (;;) {
        const ssize_t n = ::read(fd, buffer, sizeof buffer);
        if (n <= 0) break; // nothing more (the reading end does not wait)
        for (int out : {terminal, app}) {
            if (out < 0) continue;
            ssize_t done = 0;
            while (done < n) {
                const ssize_t wrote = ::write(out, buffer + done, static_cast<size_t>(n - done));
                if (wrote <= 0) break;
                done += wrote;
            }
        }
    }
}

} // namespace rtk
