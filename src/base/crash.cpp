#include "base/crash.h"

#include <csignal>
#include <cstring>

#include <execinfo.h>
#include <unistd.h>

#include "base/log.h"

namespace rtk {

#if defined(__SANITIZE_ADDRESS__)

void install_crash_handler() {}

#else

namespace {

// Only async-signal-safe calls in here: write() and backtrace_symbols_fd().
void write_text(int fd, const char *text) {
    ssize_t ignored = ::write(fd, text, std::strlen(text));
    (void)ignored;
}

void report(int fd, int signal_number, void *const *frames, int count) {
    if (fd < 0) return;
    write_text(fd, "\nremux-toolkit crashed: signal ");
    char digits[12];
    int n = 0, value = signal_number;
    do {
        digits[n++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value > 0 && n < 11);
    while (n > 0) {
        ssize_t ignored = ::write(fd, &digits[--n], 1);
        (void)ignored;
    }
    write_text(fd, "\ncall stack:\n");
    ::backtrace_symbols_fd(frames, count, fd);
}

void on_fatal_signal(int signal_number) {
    void *frames[64];
    int count = ::backtrace(frames, 64);
    // what a library wrote to the terminal just before (a captured stream) first
    log_drain_stderr();
    report(log_terminal_fd(), signal_number, frames, count);
    report(log_app_fd(), signal_number, frames, count);
    // Back to the default action, so the exit status still names the signal.
    ::signal(signal_number, SIG_DFL);
    ::raise(signal_number);
}

} // namespace

void install_crash_handler() {
    // backtrace() loads its helper library on first use; do that now, not
    // inside the handler.
    void *warm[1];
    ::backtrace(warm, 1);

    struct sigaction action{};
    action.sa_handler = on_fatal_signal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_NODEFER;
    for (int s : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL}) ::sigaction(s, &action, nullptr);
}

#endif

} // namespace rtk
