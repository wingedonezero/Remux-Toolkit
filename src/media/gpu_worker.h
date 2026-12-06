// Starting the GPU worker (rtk-gpu) for one task and reading what it reports.
// The worker is a program of its own, next to the app: it is the only one
// that links torch, so the app starts and works without torch installed, and
// when the task ends the worker exits, which frees the GPU memory.

#ifndef RTK_ENGINE_GPU_WORKER_H
#define RTK_ENGINE_GPU_WORKER_H

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "base/error.h"

namespace rtk {

struct GpuWorkerCallbacks {
    std::function<void(double done)> on_progress;
    // The worker's result message, as the JSON text it sent.
    std::function<void(const std::string &json)> on_result;
};

// Runs `rtk-gpu <arguments>` with the GPU pinned to device (unless
// HIP_VISIBLE_DEVICES is already set) and waits for it. The worker's log
// messages become log lines; whatever it or a library prints to standard
// error becomes detail lines. An error is returned when the worker is not
// there, could not be started, crashed, reported a failure or sent no result.
Result<void> run_gpu_worker(const std::vector<std::string> &arguments, int device, const std::atomic<bool> &cancel,
                            const GpuWorkerCallbacks &callbacks);

// The GPU worker kept running for a task that takes many requests (the
// frame descriptors of a match: one request per batch of pictures). The
// model is made ready once, every request is answered in turn, and the
// worker exits when the session ends, which frees the GPU memory.
//
// The worker runs under a thread of its own that reads what it says; ask()
// and finish() are called from the thread that started the session.
class GpuSession {
  public:
    // Starts `rtk-gpu <arguments>` and waits until it says it is ready. Fails
    // as run_gpu_worker does, and when the worker ends before it is ready.
    // `ready`, when given, receives the worker's first reply (JSON text).
    static Result<std::unique_ptr<GpuSession>> start(const std::vector<std::string> &arguments, int device,
                                                     const std::atomic<bool> &cancel, std::string *ready = nullptr);
    ~GpuSession(); // ends the session if finish() was not called

    GpuSession(const GpuSession &) = delete;
    GpuSession &operator=(const GpuSession &) = delete;

    // Sends one request (a JSON object, without a line break) and waits for
    // its reply, given back as JSON text. Fails when the worker reported an
    // error or ended instead.
    Result<std::string> ask(const std::string &request);

    // Tells the worker there is no more and waits for it to end. An error
    // when it did not end well.
    Result<void> finish();

  private:
    GpuSession() = default;
    void close_input();

    std::thread reader_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::string> replies_;
    bool ended_ = false;
    Result<void> outcome_;
    int input_ = -1;
};

} // namespace rtk

#endif
