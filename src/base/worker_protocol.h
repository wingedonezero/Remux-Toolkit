// What a worker says to the engine while it runs: one JSON object per line on
// its standard output. Header-only on purpose: the GPU worker is built apart
// from the other programs (no sanitizers, linked with torch) and shares no
// object code with them, only this file.
//
//   {"type":"log","level":"info","text":"..."}       a log line (level: error, warning, ok, info, detail)
//   {"type":"progress","done":0.25}                  how far the task is, 0 to 1
//   {"type":"result", ...}                           the task's result; its fields are the task's own
//   {"type":"error","text":"..."}                    the task failed; the worker then exits non-zero
//   {"type":"reply", ...}                            a task that takes requests while it runs (one JSON
//                                                    object per line on its standard input) answers each
//                                                    with one of these, and sends one when it is ready
//                                                    for the first; its result comes when the input ends
//
// Anything a worker or a library under it prints to standard error is not
// part of the protocol: the engine logs it as detail lines of the worker.

#ifndef RTK_BASE_WORKER_PROTOCOL_H
#define RTK_BASE_WORKER_PROTOCOL_H

#include <cstdio>
#include <string>
#include <string_view>

#include <json.hpp>

namespace rtk::worker {

inline void send(const nlohmann::json &message) {
    std::string line = message.dump();
    line += '\n';
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fflush(stdout);
}

inline void send_log(std::string_view level, std::string_view text) {
    send({{"type", "log"}, {"level", level}, {"text", text}});
}

inline void send_progress(double done) {
    send({{"type", "progress"}, {"done", done}});
}

inline void send_error(std::string_view text) {
    send({{"type", "error"}, {"text", text}});
}

// fields: the reply's own fields; "type" is added here.
inline void send_reply(nlohmann::json fields) {
    fields["type"] = "reply";
    send(fields);
}

// fields: the task's own result fields; "type" is added here.
inline void send_result(nlohmann::json fields) {
    fields["type"] = "result";
    send(fields);
}

} // namespace rtk::worker

#endif
