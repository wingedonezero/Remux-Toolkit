#include "tools/tmm_cleaner/tmm_cleaner.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <format>

#include <dirent.h>
#include <unistd.h>

#include "base/pyos.h"
#include "base/pytext.h"

namespace rtk::tmm_cleaner {

namespace {

constexpr std::array<std::string_view, 7> kImages = {".jpg", ".jpeg", ".png", ".tbn", ".webp", ".gif", ".bmp"};
constexpr std::array<std::string_view, 1> kNfo = {".nfo"};
constexpr std::array<std::string_view, 7> kSubs = {".srt", ".sub", ".ass", ".ssa", ".idx", ".vtt", ".smi"};

template <std::size_t N> bool in(const std::array<std::string_view, N> &set, std::string_view ext) {
    return std::find(set.begin(), set.end(), ext) != set.end();
}

void scan_into(const std::string &dir, const std::string &rel, const Options &options, std::vector<Entry> &out) {
    const py::Listing listing = py::listdir_walk(dir);
    for (const std::string &name : listing.files) {
        const std::string full = py::join(dir, name);
        if (py::islink(full)) continue; // a link is never followed, never deleted
        std::string reason = classify(name, options);
        if (reason.empty()) continue;
        out.push_back(
            {full, rel.empty() ? name : rel + "/" + name, py::getsize(full).value_or(0), std::move(reason), true});
    }
    if (!options.recurse) return;
    for (const std::string &name : listing.dirs) {
        const std::string full = py::join(dir, name);
        if (!py::islink(full)) scan_into(full, rel.empty() ? name : rel + "/" + name, options, out);
    }
}

bool is_empty_dir(const std::string &path) {
    DIR *dir = opendir(path.c_str());
    if (!dir) return false;
    bool empty = true;
    while (const dirent *entry = readdir(dir)) {
        const std::string_view name = entry->d_name;
        if (name != "." && name != "..") {
            empty = false;
            break;
        }
    }
    closedir(dir);
    return empty;
}

void prune(const std::string &dir, bool is_root, int &removed) {
    for (const std::string &name : py::listdir_walk(dir).dirs) {
        const std::string full = py::join(dir, name);
        if (!py::islink(full)) prune(full, false, removed);
    }
    if (is_root) return;
    if (is_empty_dir(dir) && rmdir(dir.c_str()) == 0) removed++;
}

} // namespace

std::string classify(std::string_view filename, const Options &options) {
    const std::string ext = py::lower_for_compare(py::splitext(filename).second);
    if (ext.empty() || ext == ".txt") return {}; // never, whatever is asked
    if (options.del_images && in(kImages, ext)) return "artwork";
    if (options.del_nfo && in(kNfo, ext)) return "nfo";
    if (options.del_subs && in(kSubs, ext)) return "subtitle";
    return {};
}

std::string reason_label(std::string_view reason) {
    if (reason == "artwork") return "artwork / poster";
    if (reason == "nfo") return ".nfo metadata";
    return std::string(reason);
}

std::string human_size(std::uint64_t bytes) {
    double num = static_cast<double>(bytes);
    for (const std::string_view unit : {"B", "KB", "MB", "GB", "TB"}) {
        if (num < 1024.0 || unit == "TB")
            return unit == "B" ? std::format("{} B", static_cast<std::uint64_t>(num))
                               : std::format("{:.1f} {}", num, unit);
        num /= 1024.0;
    }
    return {};
}

std::vector<Entry> scan_folder(const std::string &folder, const Options &options) {
    std::vector<Entry> entries;
    scan_into(folder, "", options, entries);
    // entries.sort(key=lambda e: e["rel"].lower())
    std::vector<std::pair<std::string, std::size_t>> keys;
    for (std::size_t i = 0; i < entries.size(); i++) keys.emplace_back(py::lower(entries[i].rel), i);
    std::stable_sort(keys.begin(), keys.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<Entry> sorted;
    for (const auto &key : keys) sorted.push_back(std::move(entries[key.second]));
    return sorted;
}

Result<void> remove_file(const std::string &path) {
    if (unlink(path.c_str()) != 0) return fail(Msg::FileWriteFailed, py::oserror_text(errno, path));
    return {};
}

int remove_empty_dirs(const std::string &root) {
    int removed = 0;
    prune(root, true, removed);
    return removed;
}

} // namespace rtk::tmm_cleaner
