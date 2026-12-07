#include "base/tool_settings.h"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <stdexcept>
#include <utility>

#include <tomlc17.h>

namespace rtk {

namespace {

bool plain_key(std::string_view key) {
    if (key.empty()) return false;
    for (char c : key)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    return true;
}

std::string toml_string(std::string_view s) {
    std::string out = "\"";
    for (char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\t': out += "\\t"; break;
        case '\r': out += "\\r"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)
                out += std::format("\\u{:04x}", static_cast<unsigned>(static_cast<unsigned char>(c)));
            else
                out += c;
        }
    }
    return out + "\"";
}

// A number as TOML reads it back as a number: the shortest text that gives
// the same value, with ".0" when it would otherwise read as a whole number.
std::string toml_number(double v) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v < 0 ? "-inf" : "inf";
    std::string text = std::format("{}", v);
    if (text.find_first_of(".e") == std::string::npos) text += ".0";
    return text;
}

struct Render {
    std::string operator()(bool v) const { return v ? "true" : "false"; }
    std::string operator()(std::int64_t v) const { return std::to_string(v); }
    std::string operator()(double v) const { return toml_number(v); }
    std::string operator()(const std::string &v) const { return toml_string(v); }
    std::string operator()(const std::vector<std::string> &v) const {
        std::string out = "[";
        for (std::size_t i = 0; i < v.size(); i++) out += (i ? ", " : "") + toml_string(v[i]);
        return out + "]";
    }
};

// The file's value as the kind the default has; false when it is another kind.
bool take(const toml_datum_t &v, const SettingValue &kind, SettingValue &out) {
    if (std::holds_alternative<bool>(kind)) {
        if (v.type != TOML_BOOLEAN) return false;
        out = v.u.boolean;
        return true;
    }
    if (std::holds_alternative<std::int64_t>(kind)) {
        if (v.type != TOML_INT64) return false;
        out = static_cast<std::int64_t>(v.u.int64);
        return true;
    }
    if (std::holds_alternative<double>(kind)) { // a whole number is a number too
        if (v.type == TOML_INT64) {
            out = static_cast<double>(v.u.int64);
            return true;
        }
        if (v.type != TOML_FP64) return false;
        out = v.u.fp64;
        return true;
    }
    if (std::holds_alternative<std::string>(kind)) {
        if (v.type != TOML_STRING) return false;
        out = std::string(v.u.str.ptr, static_cast<std::size_t>(v.u.str.len));
        return true;
    }
    if (v.type != TOML_ARRAY) return false;
    std::vector<std::string> items;
    for (int i = 0; i < v.u.arr.size; i++) {
        const toml_datum_t &item = v.u.arr.elem[i];
        if (item.type != TOML_STRING) return false;
        items.emplace_back(item.u.str.ptr, static_cast<std::size_t>(item.u.str.len));
    }
    out = std::move(items);
    return true;
}

} // namespace

ToolSettings::ToolSettings(std::string path, std::vector<SettingDefault> defaults)
    : path_(std::move(path)), defaults_(std::move(defaults)) {
    for (std::size_t i = 0; i < defaults_.size(); i++) {
        if (!plain_key(defaults_[i].key))
            throw std::logic_error(std::format("setting '{}': not a plain key", defaults_[i].key));
        for (std::size_t j = 0; j < i; j++)
            if (defaults_[j].key == defaults_[i].key)
                throw std::logic_error(std::format("setting '{}' is named twice", defaults_[i].key));
        values_.push_back(defaults_[i].value);
    }
}

std::size_t ToolSettings::index(std::string_view key) const {
    for (std::size_t i = 0; i < defaults_.size(); i++)
        if (defaults_[i].key == key) return i;
    throw std::logic_error(std::format("{}: no setting '{}'", path_, key));
}

namespace {
template <class T> const T &get_as(const SettingValue &value, std::string_view key) {
    if (const T *found = std::get_if<T>(&value)) return *found;
    throw std::logic_error(std::format("setting '{}' is asked for as another kind than it is", key));
}
} // namespace

bool ToolSettings::flag(std::string_view key) const {
    return get_as<bool>(values_[index(key)], key);
}
std::int64_t ToolSettings::whole(std::string_view key) const {
    return get_as<std::int64_t>(values_[index(key)], key);
}
double ToolSettings::number(std::string_view key) const {
    return get_as<double>(values_[index(key)], key);
}
const std::string &ToolSettings::text(std::string_view key) const {
    return get_as<std::string>(values_[index(key)], key);
}
const std::vector<std::string> &ToolSettings::list(std::string_view key) const {
    return get_as<std::vector<std::string>>(values_[index(key)], key);
}

void ToolSettings::set(std::string_view key, SettingValue value) {
    const std::size_t i = index(key);
    if (std::holds_alternative<double>(values_[i]) && std::holds_alternative<std::int64_t>(value))
        value = static_cast<double>(std::get<std::int64_t>(value));
    if (value.index() != values_[i].index())
        throw std::logic_error(std::format("setting '{}' is given a value of another kind than it is", key));
    values_[i] = std::move(value);
}

void ToolSettings::reset() {
    for (std::size_t i = 0; i < defaults_.size(); i++) values_[i] = defaults_[i].value;
}

std::string ToolSettings::render() const {
    std::string out = "# Written by Remux-Toolkit when this tool's tab closes. A setting that is\n"
                      "# missing or of the wrong kind is put back at its default.\n\n";
    for (std::size_t i = 0; i < defaults_.size(); i++)
        out += std::format("{} = {}\n", defaults_[i].key, std::visit(Render{}, values_[i]));
    return out;
}

std::vector<Error> ToolSettings::load() {
    std::vector<Error> problems;
    reset();
    std::error_code ec;
    if (!std::filesystem::exists(path_, ec)) return problems; // not there yet: all defaults
    toml_result_t parsed = toml_parse_file_ex(path_.c_str());
    if (!parsed.ok) {
        problems.push_back(
            {Msg::SettingsFileInvalid, std::format("{}: {} (the defaults are used)", path_, parsed.errmsg)});
        toml_free(parsed);
        return problems;
    }
    for (std::size_t i = 0; i < defaults_.size(); i++) {
        const toml_datum_t found = toml_get(parsed.toptab, defaults_[i].key.c_str());
        if (found.type == TOML_UNKNOWN) continue; // not in the file: the default
        SettingValue value;
        if (take(found, defaults_[i].value, value))
            values_[i] = std::move(value);
        else
            problems.push_back({Msg::SettingBadValue, std::format("{}: '{}' is not the kind of value it should be "
                                                                  "(the default is used)",
                                                                  path_, defaults_[i].key)});
    }
    toml_free(parsed);
    return problems;
}

Result<void> ToolSettings::save() const {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(fs::path(path_).parent_path(), ec);
    const std::string beside = path_ + ".new";
    {
        std::ofstream f(beside, std::ios::binary | std::ios::trunc);
        f << render();
        f.flush();
        if (!f)
            return fail(Msg::SettingsFileWriteFailed, std::format("cannot write {}: {}", beside, std::strerror(errno)));
    }
    if (std::rename(beside.c_str(), path_.c_str()) != 0) {
        const std::string why = std::strerror(errno);
        std::remove(beside.c_str());
        return fail(Msg::SettingsFileWriteFailed, std::format("cannot write {}: {}", path_, why));
    }
    return {};
}

} // namespace rtk
