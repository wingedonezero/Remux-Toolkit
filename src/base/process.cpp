#include "base/process.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <format>

#include <fcntl.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace rtk {

namespace {

struct Pipe {
    int read = -1, write = -1;
    bool open() {
        int fds[2];
        if (::pipe2(fds, O_CLOEXEC) != 0) return false;
        read = fds[0], write = fds[1];
        return true;
    }
    void close_read() {
        if (read >= 0) ::close(read);
        read = -1;
    }
    void close_write() {
        if (write >= 0) ::close(write);
        write = -1;
    }
    ~Pipe() {
        close_read();
        close_write();
    }
};

// Collects bytes and hands out complete lines.
class LineBuffer {
  public:
    explicit LineBuffer(const std::function<void(std::string_view)> &sink) : sink_(sink) {}
    void feed(const char *data, size_t size) {
        pending_.append(data, size);
        size_t start = 0;
        for (size_t nl; (nl = pending_.find('\n', start)) != std::string::npos; start = nl + 1) emit(start, nl);
        pending_.erase(0, start);
    }
    void finish() {
        if (!pending_.empty()) emit(0, pending_.size());
        pending_.clear();
    }

  private:
    const std::function<void(std::string_view)> &sink_;
    std::string pending_;
    void emit(size_t begin, size_t end) {
        if (end > begin && pending_[end - 1] == '\r') end--;
        if (sink_) sink_(std::string_view(pending_).substr(begin, end - begin));
    }
};

// The app's environment with the overrides applied, as execvpe wants it.
// Built before fork(): the child may only make async-signal-safe calls.
struct Environment {
    std::vector<std::string> entries;
    std::vector<char *> pointers;

    explicit Environment(const std::vector<std::pair<std::string, std::string>> &overrides) {
        for (char **e = environ; e && *e; e++) {
            std::string_view entry(*e);
            std::string_view name = entry.substr(0, entry.find('='));
            bool replaced = false;
            for (const auto &o : overrides) replaced = replaced || o.first == name;
            if (!replaced) entries.emplace_back(entry);
        }
        for (const auto &o : overrides) entries.push_back(o.first + "=" + o.second);
        for (auto &e : entries) pointers.push_back(e.data());
        pointers.push_back(nullptr);
    }
};

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

std::string ExitStatus::describe() const {
    if (cancelled) return "cancelled";
    if (exited) return std::format("exit code {}", code);
    const char *name = ::strsignal(signal);
    return std::format("killed by signal {} ({})", signal, name ? name : "unknown");
}

Result<ExitStatus> run_process(const std::vector<std::string> &argv, const ProcessOptions &options) {
    if (argv.empty()) return fail(Msg::ProcessStartFailed, "no program given");

    Pipe out, err, exec_error;
    if (!out.open() || !err.open() || !exec_error.open())
        return fail(Msg::ProcessStartFailed, std::format("cannot create a pipe: {}", std::strerror(errno)));

    // The child's standard input when the caller wants to talk to it: a pair
    // of connected sockets, the child's end and ours.
    int input[2] = {-1, -1};
    if (options.on_stdin && ::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, input) != 0)
        return fail(Msg::ProcessStartFailed,
                    std::format("cannot create a channel to the program: {}", std::strerror(errno)));

    std::vector<char *> args;
    for (const auto &a : argv) args.push_back(const_cast<char *>(a.c_str()));
    args.push_back(nullptr);
    Environment env(options.env);
    const pid_t parent = ::getpid();
    const bool merge_stderr = options.merge_stderr;
    const char *cwd = options.cwd.empty() ? nullptr : options.cwd.c_str();

    pid_t pid = ::fork();
    if (pid < 0) {
        if (input[0] >= 0) ::close(input[0]), ::close(input[1]);
        return fail(Msg::ProcessStartFailed, std::format("cannot start {}: {}", argv[0], std::strerror(errno)));
    }

    if (pid == 0) {
        // The child: only async-signal-safe calls from here to exec.
        ::prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (::getppid() != parent) ::_exit(127); // the app died between fork and prctl
        if (input[0] >= 0) {
            ::dup2(input[0], STDIN_FILENO);
        } else {
            int devnull = ::open("/dev/null", O_RDONLY);
            if (devnull >= 0) ::dup2(devnull, STDIN_FILENO);
        }
        ::dup2(out.write, STDOUT_FILENO);
        ::dup2(merge_stderr ? out.write : err.write, STDERR_FILENO);
        // (a folder that cannot be entered is reported like a program that cannot be started)
        if (cwd == nullptr || ::chdir(cwd) == 0) ::execvpe(args[0], args.data(), env.pointers.data());
        int code = errno;
        ssize_t ignored = ::write(exec_error.write, &code, sizeof(code));
        (void)ignored;
        ::_exit(127);
    }

    out.close_write();
    err.close_write();
    exec_error.close_write();
    if (input[0] >= 0) ::close(input[0]);

    // exec closes this pipe's write end on success; a failed exec writes errno first.
    int exec_errno = 0;
    ssize_t got;
    do {
        got = ::read(exec_error.read, &exec_errno, sizeof(exec_errno));
    } while (got < 0 && errno == EINTR);
    if (got == static_cast<ssize_t>(sizeof(exec_errno))) {
        int status = 0;
        ::waitpid(pid, &status, 0);
        if (input[1] >= 0) ::close(input[1]);
        return fail(Msg::ProcessStartFailed, std::format("cannot start {}: {}", argv[0], std::strerror(exec_errno)));
    }
    if (input[1] >= 0) options.on_stdin(input[1]);

    LineBuffer out_lines(options.on_stdout_line), err_lines(options.on_stderr_line);
    ExitStatus result;
    int64_t term_sent_at = -1;
    bool killed = false;
    char buffer[65536];
    while (out.read >= 0 || err.read >= 0) {
        pollfd fds[2] = {{out.read, POLLIN, 0}, {err.read, POLLIN, 0}};
        int ready = ::poll(fds, 2, 100);
        if (ready < 0 && errno != EINTR) break;
        for (int i = 0; i < 2 && ready > 0; i++) {
            if (!(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            Pipe &pipe = i == 0 ? out : err;
            ssize_t n = ::read(pipe.read, buffer, sizeof(buffer));
            if (n > 0 && i == 0 && options.on_stdout_bytes)
                options.on_stdout_bytes(std::string_view(buffer, static_cast<size_t>(n)));
            else if (n > 0)
                (i == 0 ? out_lines : err_lines).feed(buffer, static_cast<size_t>(n));
            else if (n == 0 || errno != EINTR)
                pipe.close_read();
        }
        if (options.cancel && options.cancel->load()) {
            result.cancelled = true;
            if (term_sent_at < 0) {
                ::kill(pid, SIGTERM);
                term_sent_at = now_ms();
            } else if (!killed && now_ms() - term_sent_at >= options.kill_grace_ms) {
                ::kill(pid, SIGKILL);
                killed = true;
            }
        }
    }
    out_lines.finish();
    err_lines.finish();

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status)) {
        result.exited = true;
        result.code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result.signal = WTERMSIG(status);
    }
    return result;
}

std::string find_program(std::string_view name) {
    if (name.find('/') != std::string_view::npos)
        return ::access(std::string(name).c_str(), X_OK) == 0 ? std::string(name) : std::string();
    const char *path = std::getenv("PATH");
    std::string_view dirs = path ? path : "/usr/local/bin:/usr/bin:/bin";
    while (!dirs.empty()) {
        size_t colon = dirs.find(':');
        std::string_view dir = dirs.substr(0, colon);
        dirs = colon == std::string_view::npos ? std::string_view() : dirs.substr(colon + 1);
        if (dir.empty()) continue;
        std::string candidate = std::string(dir) + "/" + std::string(name);
        if (::access(candidate.c_str(), X_OK) == 0) return candidate;
    }
    return {};
}

std::string program_dir() {
    char buffer[4096];
    ssize_t n = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (n <= 0) return ".";
    std::string path(buffer, static_cast<size_t>(n));
    size_t slash = path.rfind('/');
    return slash == std::string::npos ? "." : path.substr(0, slash);
}

} // namespace rtk
