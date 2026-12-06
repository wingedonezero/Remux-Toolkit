// A page's worker: one job on a thread of its own, with a way to say things
// back on the window's thread and a way to be stopped. The job is a plain
// function (a tool's own code, which knows nothing of Qt); what it reports is
// handed to `post`, which runs it on the window's thread, and never once the
// page is gone.
//
// A Worker belongs to a page (or a part of one). When it is destroyed it asks
// the job to stop and waits for the thread: a closed tab leaves nothing running.

#ifndef RTK_GUI_WORKER_H
#define RTK_GUI_WORKER_H

#include <atomic>
#include <functional>
#include <thread>
#include <utility>

#include <QObject>
#include <QPointer>

class Worker {
  public:
    using Post = std::function<void(std::function<void()>)>;
    using Job = std::function<void(const std::atomic<bool> &cancel, const Post &post)>;

    Worker() = default;
    Worker(const Worker &) = delete;
    Worker &operator=(const Worker &) = delete;
    ~Worker() { stop(); }

    bool running() const { return running_; }

    // Runs the job. `finished` is called on the window's thread once it has
    // returned (cancelled or not). owner: the widget the reports are for.
    void start(QObject *owner, Job job, std::function<void()> finished) {
        stop();
        cancel_ = false;
        running_ = true;
        const QPointer<QObject> guard(owner);
        Post post = [guard](std::function<void()> report) {
            if (guard) QMetaObject::invokeMethod(guard.data(), std::move(report), Qt::QueuedConnection);
        };
        thread_ = std::thread([this, job = std::move(job), post, finished = std::move(finished)] {
            job(cancel_, post);
            post([this, finished] {
                running_ = false;
                if (finished) finished();
            });
        });
    }

    // Asks the job to stop; it ends when it next looks.
    void cancel() { cancel_ = true; }

    // Asks the job to stop and waits until its thread has ended.
    void stop() {
        cancel_ = true;
        if (thread_.joinable()) thread_.join();
        running_ = false;
    }

  private:
    std::thread thread_;
    std::atomic<bool> cancel_{false};
    bool running_ = false; // the window's thread only
};

#endif
