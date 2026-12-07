// Running other programs: external tools (mkvmerge, ffmpeg) and the app's own
// workers. One way for all of them:
//
// - the child's output comes back line by line while it runs;
// - a child never outlives the app: the kernel kills it if the app dies;
// - cancel asks it to stop (SIGTERM), waits a moment, then kills it;
// - how it ended (exit code, or the signal that killed it) is always known.

#ifndef RTK_BASE_PROCESS_H
#define RTK_BASE_PROCESS_H

#include <atomic>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/error.h"

namespace rtk {

struct ExitStatus {
    bool exited = false;    // ended by itself (code is valid)
    int code = -1;          // its exit code
    int signal = 0;         // the signal that killed it, when not exited
    bool cancelled = false; // we stopped it because cancel was set

    bool ok() const { return exited && code == 0; }
    // "exit code 3", "killed by signal 11 (Segmentation fault)", "cancelled".
    std::string describe() const;
};

struct ProcessOptions {
    // Added to (or replacing in) the app's own environment.
    std::vector<std::pair<std::string, std::string>> env;
    // Called for each complete line, without its newline, from the thread
    // that called run_process().
    std::function<void(std::string_view)> on_stdout_line;
    std::function<void(std::string_view)> on_stderr_line;
    // When set, standard output is handed over as the raw bytes read, in
    // pieces of any size, and on_stdout_line is not used.
    std::function<void(std::string_view)> on_stdout_bytes;
    // The child's standard error goes into the same pipe as its standard
    // output, so the two arrive in the order they were written.
    bool merge_stderr = false;
    // When set, the child's standard input is a channel of its own instead of
    // nothing, and this is called once, right after the child has started,
    // with the end to write to (from the thread that called run_process()).
    // Whoever is given it owns it: closing it is the end of the child's
    // input. It is a socket, so write with send(..., MSG_NOSIGNAL): a child
    // that is gone is then an error, not a signal that ends the app.
    std::function<void(int fd)> on_stdin;
    // The folder the child runs in; empty: the app's own.
    std::string cwd;
    // Checked while the child runs; once true the child is stopped.
    const std::atomic<bool> *cancel = nullptr;
    // Between SIGTERM and SIGKILL.
    int kill_grace_ms = 2000;
};

// Runs argv[0] (looked up on PATH when it has no slash) and waits for it.
// An error is returned only when it could not be started.
Result<ExitStatus> run_process(const std::vector<std::string> &argv, const ProcessOptions &options);

// The full path of a program on PATH, or "" when there is none.
std::string find_program(std::string_view name);

// The folder this program's file is in.
std::string program_dir();

} // namespace rtk

#endif
