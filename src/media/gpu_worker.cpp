#include "media/gpu_worker.h"

#include <cerrno>
#include <cstdlib>
#include <deque>

#include <sys/socket.h>
#include <unistd.h>

#include <json.hpp>

#include "base/log.h"
#include "base/process.h"

namespace rtk {

namespace {

LogLevel level_from(const std::string &name) {
    if (name == "error") return LogLevel::Error;
    if (name == "warning") return LogLevel::Warning;
    if (name == "ok") return LogLevel::Ok;
    if (name == "detail") return LogLevel::Detail;
    return LogLevel::Info;
}

} // namespace

namespace {

// Runs the worker and reads what it says until it ends. on_reply and on_stdin
// are a session's; a single task leaves them empty.
Result<void> run_worker(const std::vector<std::string> &arguments, int device, const std::atomic<bool> &cancel,
                        const GpuWorkerCallbacks &callbacks,
                        const std::function<void(const std::string &json)> &on_reply,
                        const std::function<void(int fd)> &on_stdin) {
    std::string program = program_dir() + "/rtk-gpu";
    if (::access(program.c_str(), X_OK) != 0)
        return fail(Msg::GpuWorkerMissing,
                    std::format("GPU features are unavailable: the GPU worker is not installed ({}). It is built "
                                "when torch is present (./build.sh torch).",
                                program));

    std::vector<std::string> argv = {program};
    argv.insert(argv.end(), arguments.begin(), arguments.end());

    ProcessOptions options;
    options.cancel = &cancel;
    options.on_stdin = on_stdin;
    // An explicit HIP_VISIBLE_DEVICES in the environment wins over the setting.
    if (std::getenv("HIP_VISIBLE_DEVICES") == nullptr)
        options.env.emplace_back("HIP_VISIBLE_DEVICES", std::to_string(device));

    bool got_result = false;
    std::string failure;
    std::deque<std::string> last_lines; // of standard error, for a crash report

    options.on_stdout_line = [&](std::string_view line) {
        nlohmann::json message = nlohmann::json::parse(line, nullptr, /*allow_exceptions=*/false);
        if (!message.is_object() || !message.contains("type") || !message["type"].is_string()) {
            log_msg(Msg::GpuWorkerBadMessage, LogLevel::Warning, "GPU worker: a line that is no message: {}", line);
            return;
        }
        const std::string type = message["type"];
        if (type == "log") {
            log_line({level_from(message.value("level", "info")), Msg::None, "gpu", message.value("text", ""), false});
        } else if (type == "progress") {
            if (callbacks.on_progress) callbacks.on_progress(message.value("done", 0.0));
        } else if (type == "result") {
            got_result = true;
            if (callbacks.on_result) callbacks.on_result(message.dump());
        } else if (type == "reply" && on_reply) {
            on_reply(message.dump());
        } else if (type == "error") {
            failure = message.value("text", "the GPU worker reported a failure without a text");
        } else {
            log_msg(Msg::GpuWorkerBadMessage, LogLevel::Warning, "GPU worker: unknown message type '{}'", type);
        }
    };
    options.on_stderr_line = [&](std::string_view line) {
        last_lines.emplace_back(line);
        if (last_lines.size() > 20) last_lines.pop_front();
        log_line({LogLevel::Detail, Msg::None, "gpu", std::string(line), false});
    };

    auto status = run_process(argv, options);
    if (!status) return std::unexpected(status.error());
    if (status->cancelled) return fail(Msg::GpuWorkerFailed, "GPU worker: cancelled");
    if (!failure.empty()) return fail(Msg::GpuWorkerFailed, "GPU worker: " + failure);
    if (!status->ok()) {
        // It died without saying why: its last lines are the only account there is.
        for (const std::string &line : last_lines) log_line({LogLevel::Error, Msg::None, "gpu", line, false});
        return fail(Msg::GpuWorkerCrashed, std::format("GPU worker ended abnormally: {}", status->describe()));
    }
    if (!got_result) return fail(Msg::GpuWorkerFailed, "GPU worker ended without a result");
    return {};
}

} // namespace

Result<void> run_gpu_worker(const std::vector<std::string> &arguments, int device, const std::atomic<bool> &cancel,
                            const GpuWorkerCallbacks &callbacks) {
    return run_worker(arguments, device, cancel, callbacks, {}, {});
}

Result<std::unique_ptr<GpuSession>> GpuSession::start(const std::vector<std::string> &arguments, int device,
                                                      const std::atomic<bool> &cancel, std::string *ready) {
    std::unique_ptr<GpuSession> session(new GpuSession());
    GpuSession *self = session.get();
    self->reader_ = std::thread([self, arguments, device, &cancel] {
        Result<void> outcome = run_worker(
            arguments, device, cancel, {},
            [self](const std::string &json) {
                std::lock_guard lock(self->mutex_);
                self->replies_.push_back(json);
                self->changed_.notify_all();
            },
            [self](int fd) {
                std::lock_guard lock(self->mutex_);
                self->input_ = fd;
            });
        std::lock_guard lock(self->mutex_);
        self->outcome_ = std::move(outcome);
        self->ended_ = true;
        self->changed_.notify_all();
    });
    // its first reply says the model is ready
    std::unique_lock lock(self->mutex_);
    self->changed_.wait(lock, [self] { return !self->replies_.empty() || self->ended_; });
    if (self->replies_.empty()) {
        Result<void> outcome = self->outcome_;
        lock.unlock();
        self->reader_.join();
        if (!outcome) return std::unexpected(outcome.error());
        return fail(Msg::GpuWorkerFailed, "GPU worker ended before it was ready");
    }
    if (ready) *ready = self->replies_.front();
    self->replies_.pop_front();
    lock.unlock();
    return session;
}

Result<std::string> GpuSession::ask(const std::string &request) {
    std::unique_lock lock(mutex_);
    if (!ended_ && input_ >= 0) {
        const std::string line = request + "\n";
        size_t sent = 0;
        while (sent < line.size()) {
            const ssize_t n = ::send(input_, line.data() + sent, line.size() - sent, MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break; // the worker is gone: how it ended is told below
            sent += static_cast<size_t>(n);
        }
    }
    changed_.wait(lock, [this] { return !replies_.empty() || ended_; });
    if (replies_.empty()) {
        if (!outcome_) return std::unexpected(outcome_.error());
        return fail(Msg::GpuWorkerFailed, "GPU worker ended without answering");
    }
    std::string reply = std::move(replies_.front());
    replies_.pop_front();
    return reply;
}

void GpuSession::close_input() {
    std::lock_guard lock(mutex_);
    if (input_ >= 0) ::close(input_);
    input_ = -1;
}

Result<void> GpuSession::finish() {
    close_input();
    if (reader_.joinable()) reader_.join();
    std::lock_guard lock(mutex_);
    return outcome_;
}

GpuSession::~GpuSession() {
    (void)finish();
}

} // namespace rtk
