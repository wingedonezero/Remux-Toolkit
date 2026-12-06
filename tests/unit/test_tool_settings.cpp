// A tool's settings file (base/tool_settings.h) and the folders (base/folders.h).

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <unistd.h>

#include "base/folders.h"
#include "base/tool_settings.h"
#include "check.h"

namespace {

namespace fs = std::filesystem;

// A folder of this run's own, on disk under build/ (never the system's temp folder).
std::string scratch(const char *name) {
    const fs::path dir = fs::current_path() / "build" / "unit-tmp" / (std::to_string(getpid()) + "-" + name);
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir.string();
}

std::vector<rtk::SettingDefault> defaults() {
    return {{"folder", std::string()},
            {"confidence", std::int64_t{75}},
            {"threshold", 0.5},
            {"recurse", true},
            {"languages", std::vector<std::string>{"jpn", "eng"}}};
}

void write(const std::string &path, const std::string &text) {
    std::ofstream(path, std::ios::binary) << text;
}

} // namespace

TEST(settings_defaults_without_a_file) {
    rtk::ToolSettings s(scratch("none") + "/tool.toml", defaults());
    CHECK(s.load().empty());
    CHECK_EQ(s.whole("confidence"), 75);
    CHECK_EQ(s.number("threshold"), 0.5);
    CHECK(s.flag("recurse"));
    CHECK_EQ(s.text("folder"), std::string());
    CHECK_EQ(s.list("languages").size(), std::size_t{2});
}

TEST(settings_round_trip) {
    const std::string path = scratch("round") + "/sub/tool.toml";
    rtk::ToolSettings a(path, defaults());
    a.set("folder", std::string("/media/Disc \"1\"\\x\n\tend \xC3\xA9"));
    a.set("confidence", std::int64_t{-3});
    a.set("threshold", std::int64_t{2}); // a whole number given to a number
    a.set("recurse", false);
    a.set("languages", std::vector<std::string>{});
    CHECK(a.save().has_value());
    CHECK(!fs::exists(path + ".new"));

    rtk::ToolSettings b(path, defaults());
    CHECK(b.load().empty());
    CHECK_EQ(b.text("folder"), a.text("folder"));
    CHECK_EQ(b.whole("confidence"), -3);
    CHECK_EQ(b.number("threshold"), 2.0);
    CHECK(!b.flag("recurse"));
    CHECK(b.list("languages").empty());
    CHECK_EQ(b.render(), a.render());
}

TEST(settings_wrong_kind_falls_back) {
    const std::string path = scratch("kind") + "/tool.toml";
    write(path, "confidence = \"high\"\nthreshold = 1\nrecurse = false\nsomeone_elses = 4\n");
    rtk::ToolSettings s(path, defaults());
    const auto problems = s.load();
    CHECK_EQ(problems.size(), std::size_t{1});
    CHECK(!problems.empty() && problems[0].code == rtk::Msg::SettingBadValue);
    CHECK_EQ(s.whole("confidence"), 75); // the default
    CHECK_EQ(s.number("threshold"), 1.0);
    CHECK(!s.flag("recurse"));
    CHECK(s.render().find("someone_elses") == std::string::npos);
}

TEST(settings_unparsable_file_is_all_defaults) {
    const std::string path = scratch("bad") + "/tool.toml";
    write(path, "confidence = = 3\n");
    rtk::ToolSettings s(path, defaults());
    const auto problems = s.load();
    CHECK_EQ(problems.size(), std::size_t{1});
    CHECK(!problems.empty() && problems[0].code == rtk::Msg::SettingsFileInvalid);
    CHECK_EQ(s.whole("confidence"), 75);
}

TEST(settings_mistakes_in_the_tool_throw) {
    rtk::ToolSettings s(scratch("throw") + "/tool.toml", defaults());
    bool threw = false;
    try {
        (void)s.whole("no_such");
    } catch (const std::logic_error &) {
        threw = true;
    }
    CHECK(threw);
    threw = false;
    try {
        (void)s.text("confidence");
    } catch (const std::logic_error &) {
        threw = true;
    }
    CHECK(threw);
    threw = false;
    try {
        s.set("recurse", std::string("yes"));
    } catch (const std::logic_error &) {
        threw = true;
    }
    CHECK(threw);
    threw = false;
    try {
        rtk::ToolSettings twice("x", {{"a", true}, {"a", false}});
    } catch (const std::logic_error &) {
        threw = true;
    }
    CHECK(threw);
}

TEST(two_tools_with_the_same_key_do_not_meet) {
    const std::string dir = scratch("two");
    setenv("RTK_HOME", dir.c_str(), 1);
    const rtk::Folders folders = rtk::app_folders();
    unsetenv("RTK_HOME");
    CHECK_EQ(folders.settings_file("crc_tool"), dir + "/config/crc_tool.toml");
    rtk::ToolSettings a(folders.settings_file("crc_tool"), {{"folder", std::string("a")}});
    rtk::ToolSettings b(folders.settings_file("tmm_cleaner"), {{"folder", std::string("b")}});
    a.set("folder", std::string("/one"));
    CHECK(a.save().has_value());
    CHECK(b.save().has_value());
    rtk::ToolSettings again(folders.settings_file("tmm_cleaner"), {{"folder", std::string("b")}});
    CHECK(again.load().empty());
    CHECK_EQ(again.text("folder"), std::string("b"));
}

TEST(empty_folder_removes_what_is_inside_only) {
    const std::string dir = scratch("empty");
    const fs::path outside = fs::path(dir) / "outside";
    const fs::path temp = fs::path(dir) / "temp" / "tool";
    fs::create_directories(outside);
    std::ofstream(outside / "keep.txt") << "keep";
    fs::create_directories(temp / "deep" / "er");
    std::ofstream(temp / "deep" / "er" / "track.bin") << "x";
    std::ofstream(temp / "left.tmp") << "x";
    fs::create_directory_symlink(outside, temp / "link");

    CHECK(rtk::empty_folder(temp.string()).has_value());
    CHECK(fs::is_directory(temp));
    CHECK(fs::is_empty(temp));
    CHECK(fs::exists(outside / "keep.txt")); // the link went, not what it pointed at

    // a folder that is not there is made
    CHECK(rtk::empty_folder((fs::path(dir) / "new" / "one").string()).has_value());
    CHECK(fs::is_directory(fs::path(dir) / "new" / "one"));
}
