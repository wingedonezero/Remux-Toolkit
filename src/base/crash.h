// The crash handler: when the program dies on a fatal signal (a segfault, an
// abort), it writes which signal and the call stack to the terminal and to
// the app log before it goes, so a crash leaves a record even when nobody was
// watching the terminal.

#ifndef RTK_BASE_CRASH_H
#define RTK_BASE_CRASH_H

namespace rtk {

// Call once at start, after the app log is open (it reads log_app_fd()).
// A build with the address sanitizer keeps the sanitizer's own report instead.
void install_crash_handler();

} // namespace rtk

#endif
