#include "base/pyos.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <format>

#include <dirent.h>
#include <sys/stat.h>

#include "base/pytext.h"

namespace rtk::py {

std::pair<std::string, std::string> splitext(std::string_view path) {
    const std::size_t sep = path.rfind('/');
    const std::size_t dot = path.rfind('.');
    const std::size_t name = sep == std::string_view::npos ? 0 : sep + 1;
    if (dot != std::string_view::npos && dot >= name) {
        for (std::size_t i = name; i < dot; i++)
            if (path[i] != '.') return {std::string(path.substr(0, dot)), std::string(path.substr(dot))};
    }
    return {std::string(path), std::string()};
}

std::string basename(std::string_view path) {
    const std::size_t sep = path.rfind('/');
    return std::string(sep == std::string_view::npos ? path : path.substr(sep + 1));
}

std::string dirname(std::string_view path) {
    const std::size_t sep = path.rfind('/');
    std::string_view head = sep == std::string_view::npos ? std::string_view() : path.substr(0, sep + 1);
    if (!head.empty() && head.find_first_not_of('/') != std::string_view::npos)
        head = head.substr(0, head.find_last_not_of('/') + 1);
    return std::string(head);
}

std::string join(std::string_view a, std::string_view b) {
    if (!b.empty() && b.front() == '/') return std::string(b);
    if (a.empty() || a.back() == '/') return std::string(a) + std::string(b);
    return std::string(a) + "/" + std::string(b);
}

bool isdir(const std::string &path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool isfile(const std::string &path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool islink(const std::string &path) {
    struct stat st {};
    return lstat(path.c_str(), &st) == 0 && S_ISLNK(st.st_mode);
}

std::optional<std::uint64_t> getsize(const std::string &path) {
    struct stat st {};
    if (stat(path.c_str(), &st) != 0) return std::nullopt;
    return static_cast<std::uint64_t>(st.st_size);
}

std::string realpath(const std::string &path) {
    std::error_code ec;
    const auto real = std::filesystem::weakly_canonical(std::filesystem::absolute(path, ec), ec);
    if (ec) return path;
    std::string text = real.string();
    while (text.size() > 1 && text.back() == '/') text.pop_back();
    return text;
}

Listing listdir_walk(const std::string &path, bool *readable) {
    Listing out;
    DIR *dir = opendir(path.c_str());
    if (readable) *readable = dir != nullptr;
    if (!dir) return out;
    while (const dirent *entry = readdir(dir)) {
        const std::string name = entry->d_name;
        if (name == "." || name == "..") continue;
        bool is_dir = entry->d_type == DT_DIR;
        if (entry->d_type == DT_LNK || entry->d_type == DT_UNKNOWN) is_dir = isdir(join(path, name));
        (is_dir ? out.dirs : out.files).push_back(name);
    }
    closedir(dir);
    std::sort(out.dirs.begin(), out.dirs.end());
    std::sort(out.files.begin(), out.files.end());
    return out;
}

std::string oserror_text(int error, std::string_view path) {
    return std::format("[Errno {}] {}: {}", error, std::strerror(error), repr_str(path));
}

} // namespace rtk::py
