// rtk-unit: checks on code that has no command of its own to be tested
// through.
//
//   rtk-unit [filter]   every check whose name contains filter

#include <cstdio>
#include <cstring>

#include "check.h"

namespace unit {

static int failures_in_current = 0;

std::vector<Test> &tests() {
    static std::vector<Test> all;
    return all;
}

void record_failure(const char *file, int line, const std::string &what) {
    failures_in_current++;
    std::printf("    %s:%d: %s\n", file, line, what.c_str());
}

} // namespace unit

int main(int argc, char **argv) {
    const char *filter = argc > 1 ? argv[1] : "";
    int ran = 0, failed = 0;
    for (const unit::Test &test : unit::tests()) {
        if (!std::strstr(test.name, filter)) continue;
        unit::failures_in_current = 0;
        test.run();
        ran++;
        if (unit::failures_in_current > 0) failed++;
        std::printf("%s %s\n", unit::failures_in_current > 0 ? "FAILED" : "ok    ", test.name);
    }
    std::printf("%d checks, %d failed\n", ran, failed);
    return failed == 0 && ran > 0 ? 0 : 1;
}
