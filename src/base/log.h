// The log: the one funnel for the program and every library under it. A line
// goes to the sink (the engine installs one and turns lines into events for
// the front ends; with no sink, to the terminal), to the job's log files
// while a job is open, and, when it is the app's business, to the app log.
//
// Two kinds of log file, kept apart:
//
//   * The app log is about the app itself: that it started and with what,
//     which commands it ran and how each ended, every warning and error,
//     whatever a library has to say (Qt, FFmpeg, text written straight to
//     the terminal), a crash's call stack. It does not hold what a command
//     did step by step.
//   * A job's log holds everything the job did. That is the job's own file
//     (log_open_job_files), never the app log.
//
// Levels: error, warning, ok (a step that went fine), info, detail (only in
// the debug log, and on the terminal with -v). Library lines come in through
// log_line() with the library named as source.

#ifndef RTK_BASE_LOG_H
#define RTK_BASE_LOG_H

#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

#include "base/error.h"
#include "base/msg.h"

namespace rtk {

enum class LogLevel { Error, Warning, Ok, Info, Detail };

std::string_view level_name(LogLevel level);

struct LogLine {
    LogLevel level = LogLevel::Info;
    Msg code = Msg::None;
    std::string source; // the library a line comes from; empty = ours
    std::string text;
    bool heading = false; // a step heading
};

using LogSink = std::function<void(const LogLine &)>;

// Lines to sink instead of the terminal (an empty function: the terminal again).
void log_set_sink(LogSink sink);
// Detail lines on the terminal too (only matters without a sink).
void log_set_verbose(bool verbose);

// The app log of a program that runs one command and ends (the command
// line): one file, appended to on every run, each line with a timestamp.
// When the file is past limit bytes as it is opened it becomes <path>.1
// first (and .1 becomes .2, up to keep old files; the oldest goes).
Result<void> log_open_app_file(const std::string &path, long long limit = 2 * 1024 * 1024, int keep = 3);

// The app log of a program that stays open (the GUI): a new file for every
// start, <folder>/<name>_<date>_<time>.log, and of the files so named only
// the newest keep are left. Gives the file's path.
Result<std::string> log_open_session_file(const std::string &folder, const std::string &name, int keep = 10);

// A job's log (plain text, written as it goes, each line with the time of
// day in front) and, with a non-empty debug_path, a second file that also
// holds every detail line. fresh: the
// files start empty (a job's log is that run's alone); else they are added to.
Result<void> log_open_job_files(const std::string &path, const std::string &debug_path, bool fresh = false);
void log_close_job_files();

// One finished line as it is. The app log takes it when it is a warning or
// an error, comes from a library, or is logged while no command runs (the
// program starting up: the settings file brought up to date, say).
void log_line(LogLine line);

// A command begins (true) or has ended (false): what it logs step by step
// is its own, not the app log's.
void log_in_command(bool running);

// A line about the app itself (it started, a command ended): into the app
// log only, whatever else is open.
void log_app_line(const std::string &text);
// The app log has its first line: what was logged for it before the file
// was open (a library speaking up while the program started) is written now.
void log_app_ready();
// A line for the job's log files only (a command's result, which is not a
// log line but belongs in a file that holds the whole run).
void log_job_line(const std::string &text);
template <class... Args> void log_app(std::format_string<Args...> fmt, Args &&...args) {
    log_app_line(std::format(fmt, std::forward<Args>(args)...));
}

// From here on, what anything in the program writes straight to the
// terminal's error stream (a library's own complaint, the C library's last
// words before it gives up) is a log line too, source "stderr"; the
// terminal still gets it as written. For a program without a terminal
// anyone watches (the GUI). log_release_stderr() puts the stream back and
// waits for what is on its way; call it before the program ends.
Result<void> log_capture_stderr();
void log_release_stderr();
// For the moment the program dies (a fatal signal, a sanitizer's report):
// what was written and not yet read goes to the terminal and the app log.
// Only calls that are safe inside a signal handler.
void log_drain_stderr();

// The file descriptor of the app log, or -1, and of the terminal's error
// stream: for the crash handler, which may only use calls that are safe
// inside a signal handler.
int log_app_fd();
int log_terminal_fd();

template <class... Args> void log_msg(Msg code, LogLevel level, std::format_string<Args...> fmt, Args &&...args) {
    log_line({level, code, {}, std::format(fmt, std::forward<Args>(args)...), false});
}
template <class... Args> void log_text(LogLevel level, std::format_string<Args...> fmt, Args &&...args) {
    log_line({level, Msg::None, {}, std::format(fmt, std::forward<Args>(args)...), false});
}
template <class... Args> void log_step(std::format_string<Args...> fmt, Args &&...args) {
    log_line({LogLevel::Info, Msg::None, {}, std::format(fmt, std::forward<Args>(args)...), true});
}
// An Error, as an error line with its number.
void log_error(const Error &error);

} // namespace rtk

#endif
