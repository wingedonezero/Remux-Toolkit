// One tool's settings: a file of its own (config/<tool>.toml), so no tool can
// see or change another's, whatever their settings are called.
//
// A tool names its settings and their defaults once. Reading the file gives
// every setting a value: the file's where it has one of the right kind, the
// default otherwise (a file that is not there is all defaults). What the file
// holds beyond the tool's own settings is ignored and not written back.
// Writing puts every setting in the file, in the order the tool named them.
//
// As the Python app: a tool reads its settings when its tab opens and writes
// them when the tab closes.

#ifndef RTK_BASE_TOOL_SETTINGS_H
#define RTK_BASE_TOOL_SETTINGS_H

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "base/error.h"

namespace rtk {

// yes/no, a whole number, a number, a text, a list of texts
using SettingValue = std::variant<bool, std::int64_t, double, std::string, std::vector<std::string>>;

struct SettingDefault {
    std::string key; // letters, digits, _ and -
    SettingValue value;
};

class ToolSettings {
  public:
    // Every setting at its default. Throws std::logic_error for a key that is
    // empty, not a plain TOML key, or named twice (a mistake in the tool).
    ToolSettings(std::string path, std::vector<SettingDefault> defaults);

    const std::string &path() const { return path_; }

    // Reads the file. What could not be used comes back as lines to log (a
    // file that cannot be parsed, a value of the wrong kind); the settings
    // are usable whatever it returns.
    std::vector<Error> load();
    // Writes the file: beside its place first, then moved onto it, so a
    // crash or a full disk never leaves half a settings file.
    Result<void> save() const;

    // The value of a setting. Throws std::logic_error for a key the tool did
    // not name or one of another kind (a mistake in the tool, not in the file).
    bool flag(std::string_view key) const;
    std::int64_t whole(std::string_view key) const;
    double number(std::string_view key) const;
    const std::string &text(std::string_view key) const;
    const std::vector<std::string> &list(std::string_view key) const;

    // Sets a value of the setting's own kind (a whole number is taken for a
    // number). Throws std::logic_error as above.
    void set(std::string_view key, SettingValue value);
    // Every setting back at its default.
    void reset();

    // The file's text as save() writes it.
    std::string render() const;

  private:
    std::size_t index(std::string_view key) const;

    std::string path_;
    std::vector<SettingDefault> defaults_;
    std::vector<SettingValue> values_;
};

} // namespace rtk

#endif
