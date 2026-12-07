// The unit checks' few tools: TEST(name) { ... } registers a check, CHECK and
// CHECK_EQ record a failure with its file and line and let the check go on.
// rtk-unit runs every check (or those whose name contains its argument) and
// exits non-zero when any failed.

#ifndef RTK_TESTS_UNIT_CHECK_H
#define RTK_TESTS_UNIT_CHECK_H

#include <format>
#include <string>
#include <vector>

namespace unit {

struct Test {
    const char *name;
    void (*run)();
};

std::vector<Test> &tests();
void record_failure(const char *file, int line, const std::string &what);

struct Register {
    Register(const char *name, void (*run)()) { tests().push_back({name, run}); }
};

} // namespace unit

#define TEST(name)                                                                                                     \
    static void test_##name();                                                                                         \
    static const unit::Register register_##name(#name, test_##name);                                                   \
    static void test_##name()

#define CHECK(condition)                                                                                               \
    do {                                                                                                               \
        if (!(condition)) unit::record_failure(__FILE__, __LINE__, #condition);                                        \
    } while (0)

#define CHECK_EQ(actual, expected)                                                                                     \
    do {                                                                                                               \
        const auto &actual_value = (actual);                                                                           \
        const auto &expected_value = (expected);                                                                       \
        if (!(actual_value == expected_value))                                                                         \
            unit::record_failure(__FILE__, __LINE__,                                                                   \
                                 std::format("{} is {}, expected {}", #actual, actual_value, expected_value));         \
    } while (0)

#endif
