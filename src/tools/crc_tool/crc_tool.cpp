#include "tools/crc_tool/crc_tool.h"

#include <cerrno>
#include <cstdio>
#include <format>
#include <fstream>
#include <memory>

#include <zlib.h>

#include "base/md5.h"
#include "base/pyos.h"
#include "base/pytext.h"

namespace rtk::crc_tool {

namespace {

constexpr std::size_t kChunk = 1024 * 1024;

bool is_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// text ends with "(" 8 hex digits ")"
bool ends_with_crc(std::string_view text) {
    if (text.size() < 10 || text.back() != ')' || text[text.size() - 10] != '(') return false;
    for (std::size_t i = text.size() - 9; i < text.size() - 1; i++)
        if (!is_hex(text[i])) return false;
    return true;
}

struct FileClose {
    void operator()(std::FILE *f) const { std::fclose(f); }
};

// Reads the file in pieces and hands each to `feed`.
template <class Feed>
Result<void> read_file(const std::string &path, const Percent &progress, const std::atomic<bool> *cancel, Feed feed) {
    const auto size = py::getsize(path);
    if (!size) return fail(Msg::FileUnreadable, py::oserror_text(errno, path));
    std::unique_ptr<std::FILE, FileClose> file(std::fopen(path.c_str(), "rb"));
    if (!file) return fail(Msg::FileUnreadable, py::oserror_text(errno, path));
    std::vector<unsigned char> buffer(kChunk);
    std::uint64_t done = 0;
    for (;;) {
        if (cancel && cancel->load()) return fail(Msg::Cancelled, "cancelled");
        const std::size_t got = std::fread(buffer.data(), 1, buffer.size(), file.get());
        if (got == 0) {
            if (std::ferror(file.get())) return fail(Msg::FileUnreadable, py::oserror_text(errno, path));
            break;
        }
        feed(buffer.data(), got);
        done += got;
        if (progress && *size > 0) progress(static_cast<int>(done * 100 / *size));
    }
    return {};
}

} // namespace

Result<std::string> compute_crc32(const std::string &path, const Percent &progress, const std::atomic<bool> *cancel) {
    uLong crc = 0;
    auto read =
        read_file(path, progress, cancel, [&](const unsigned char *p, std::size_t n) { crc = crc32_z(crc, p, n); });
    if (!read) return std::unexpected(read.error());
    return std::format("{:08X}", static_cast<std::uint32_t>(crc));
}

Result<std::string> compute_md5(const std::string &path, const Percent &progress, const std::atomic<bool> *cancel) {
    Md5 md5;
    auto read = read_file(path, progress, cancel, [&](const unsigned char *p, std::size_t n) { md5.update(p, n); });
    if (!read) return std::unexpected(read.error());
    return md5.hex();
}

std::string strip_crc_from_name(std::string_view name) {
    auto [stem, ext] = py::splitext(name);
    // re.sub(r'\s*\([0-9A-Fa-f]{8}\)\s*$', '', stem).rstrip()
    std::string bare = py::rstrip(stem);
    if (ends_with_crc(bare)) bare = py::rstrip(std::string_view(bare).substr(0, bare.size() - 10));
    return bare + ext;
}

std::string append_crc_to_name(std::string_view name, std::string_view crc) {
    auto [stem, ext] = py::splitext(strip_crc_from_name(name));
    return std::format("{} ({}){}", stem, crc, ext);
}

std::optional<std::string> crc_in_name(std::string_view name) {
    // re.search(r'\(([0-9A-Fa-f]{8})\)(?:\.[^.]+)?$', name): the first place
    // it fits is the one before an extension, when both that and the name's
    // very end fit.
    const std::size_t dot = name.rfind('.');
    if (dot != std::string_view::npos && dot + 1 < name.size() && ends_with_crc(name.substr(0, dot)))
        return std::string(name.substr(dot - 9, 8));
    // "$" is also the place before a last newline
    if (!name.empty() && name.back() == '\n') name.remove_suffix(1);
    if (ends_with_crc(name)) return std::string(name.substr(name.size() - 9, 8));
    return std::nullopt;
}

std::string format_size(std::uint64_t bytes) {
    double b = static_cast<double>(bytes);
    for (const char *unit : {"B", "KB", "MB", "GB", "TB"}) {
        if (b < 1024) return std::format("{:.1f} {}", b, unit);
        b /= 1024;
    }
    return std::format("{:.1f} PB", b);
}

std::optional<ManifestLine> parse_manifest_line(std::string_view line) {
    // re.match(r'^([0-9a-fA-F]{32})\s+\*?(.+)$', line)
    if (line.size() < 34) return std::nullopt;
    for (std::size_t i = 0; i < 32; i++)
        if (!is_hex(line[i])) return std::nullopt;
    // the whitespace after the hash, whole characters
    std::size_t at = 32, spaces = 0;
    while (at < line.size()) {
        const auto c = static_cast<unsigned char>(line[at]);
        std::size_t length = 1;
        char32_t cp = c;
        if (c >= 0xC2 && c < 0xE0 && at + 1 < line.size()) {
            cp = static_cast<char32_t>((c & 0x1F) << 6 | (static_cast<unsigned char>(line[at + 1]) & 0x3F));
            length = 2;
        } else if (c >= 0xE0 && c < 0xF0 && at + 2 < line.size()) {
            cp = static_cast<char32_t>((c & 0x0F) << 12 | (static_cast<unsigned char>(line[at + 1]) & 0x3F) << 6 |
                                       (static_cast<unsigned char>(line[at + 2]) & 0x3F));
            length = 3;
        } else if (c >= 0x80) {
            break;
        }
        if (!py::is_space(cp)) break;
        at += length;
        spaces++;
    }
    if (spaces == 0) return std::nullopt;
    std::string_view rest = line.substr(at);
    if (rest.empty()) return std::nullopt; // (cannot be: the line is stripped)
    if (rest.front() == '*' && rest.size() > 1) rest.remove_prefix(1);
    if (rest.find('\n') != std::string_view::npos) return std::nullopt;
    return ManifestLine{std::string(line.substr(0, 32)), std::string(rest)};
}

void run_append(const std::vector<AppendRow> &rows, bool rename, const AppendEvents &events,
                const std::atomic<bool> *cancel) {
    for (const AppendRow &row : rows) {
        if (cancel && cancel->load()) break;
        auto crc = compute_crc32(
            row.path,
            [&](int percent) {
                if (events.progress) events.progress(row.row, percent);
            },
            cancel);
        if (!crc) {
            if (crc.error().code == Msg::Cancelled) break;
            if (events.error) events.error(row.row, crc.error().text);
            continue;
        }
        const std::string old_name = py::basename(row.path);
        const std::string new_name = append_crc_to_name(old_name, *crc);
        if (rename && old_name != new_name) {
            const std::string new_path = py::join(py::dirname(row.path), new_name);
            if (std::rename(row.path.c_str(), new_path.c_str()) != 0) {
                // str(OSError) of os.rename names both paths
                if (events.error)
                    events.error(row.row,
                                 std::format("{} -> {}", py::oserror_text(errno, row.path), py::repr_str(new_path)));
                continue;
            }
        }
        if (events.done) events.done(row.row, old_name, new_name, *crc);
    }
}

namespace {

void count_into(const std::string &folder, std::size_t &count) {
    const py::Listing listing = py::listdir_walk(folder);
    for (const std::string &name : listing.files)
        if (py::isfile(py::join(folder, name))) count++;
    for (const std::string &name : listing.dirs) {
        const std::string path = py::join(folder, name);
        if (!py::islink(path)) count_into(path, count);
    }
}

// os.walk(folder) with dirs.sort() and sorted(files): every file's path from
// the folder, a folder's own files before those of its sub-folders.
void walk_files(const std::string &folder, const std::string &rel, std::vector<std::string> &out) {
    const py::Listing listing = py::listdir_walk(folder);
    for (const std::string &name : listing.files) out.push_back(rel.empty() ? name : rel + "/" + name);
    for (const std::string &name : listing.dirs) {
        const std::string path = py::join(folder, name);
        if (!py::islink(path)) walk_files(path, rel.empty() ? name : rel + "/" + name, out);
    }
}

bool is_md5_name(std::string_view path) {
    return py::lower_for_compare(path).ends_with(".md5");
}

} // namespace

std::size_t count_files(const std::string &folder) {
    std::size_t count = 0;
    count_into(folder, count);
    return count;
}

Result<ManifestResult> run_manifest(const std::string &folder, const ManifestEvents &events,
                                    const std::atomic<bool> *cancel) {
    std::vector<std::string> all;
    walk_files(folder, "", all);
    std::vector<std::string> files;
    for (std::string &rel : all)
        if (!is_md5_name(py::join(folder, rel))) files.push_back(std::move(rel));

    std::string trimmed = folder;
    while (!trimmed.empty() && (trimmed.back() == '/' || trimmed.back() == '\\')) trimmed.pop_back();
    ManifestResult result;
    result.manifest_path = py::join(folder, py::basename(trimmed) + ".md5");

    std::string text;
    for (std::size_t i = 0; i < files.size(); i++) {
        if (cancel && cancel->load()) return fail(Msg::Cancelled, "cancelled");
        const std::string path = py::join(folder, files[i]);
        if (events.progress) events.progress(i, 0, files[i]);
        auto hash = compute_md5(
            path,
            [&](int percent) {
                if (events.progress) events.progress(i, percent, files[i]);
            },
            cancel);
        if (!hash) return std::unexpected(hash.error());
        text += *hash + " *" + files[i] + "\n";
        const auto size = py::getsize(path);
        if (!size) return fail(Msg::FileUnreadable, py::oserror_text(errno, path));
        result.bytes += *size;
    }
    if (files.empty()) text = "\n"; // '\n'.join([]) + '\n'

    std::ofstream out(result.manifest_path, std::ios::binary | std::ios::trunc);
    out << text;
    out.flush();
    if (!out) return fail(Msg::FileWriteFailed, py::oserror_text(errno, result.manifest_path));
    result.files = files.size();
    return result;
}

namespace {

void add_folder_tasks(const std::string &folder, std::vector<VerifyTask> &out) {
    const py::Listing listing = py::listdir_walk(folder);
    for (const std::string &name : listing.files)
        if (is_md5_name(name)) out.push_back({VerifyTask::Kind::Md5, py::join(folder, name), folder});
    for (const std::string &name : listing.files)
        if (crc_in_name(name)) out.push_back({VerifyTask::Kind::Crc, py::join(folder, name), {}});
    for (const std::string &name : listing.dirs) {
        const std::string path = py::join(folder, name);
        if (!py::islink(path)) add_folder_tasks(path, out);
    }
}

// A manifest's lines as Python reads them: UTF-8 text, a line ending at
// "\n", "\r\n" or "\r", each stripped; the ones that are manifest lines.
Result<std::vector<ManifestLine>> read_manifest(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return fail(Msg::FileUnreadable, py::oserror_text(errno, path));
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (py::decode_utf8_replace(bytes) != bytes) // open(..., encoding='utf-8') refuses it
        return fail(Msg::FileUnreadable, "'utf-8' codec can't decode the file: it is not UTF-8 text");
    std::vector<ManifestLine> lines;
    std::size_t start = 0;
    while (start <= bytes.size()) {
        std::size_t end = bytes.find_first_of("\r\n", start);
        if (end == std::string::npos) end = bytes.size();
        if (auto line = parse_manifest_line(py::strip(std::string_view(bytes).substr(start, end - start))))
            lines.push_back(std::move(*line));
        if (end >= bytes.size()) break;
        start = end + (bytes[end] == '\r' && end + 1 < bytes.size() && bytes[end + 1] == '\n' ? 2 : 1);
    }
    return lines;
}

} // namespace

std::vector<VerifyTask> verify_tasks(const std::vector<std::string> &paths) {
    std::vector<VerifyTask> out;
    for (const std::string &path : paths) {
        if (py::isdir(path))
            add_folder_tasks(path, out);
        else if (is_md5_name(path))
            out.push_back({VerifyTask::Kind::Md5, path, py::dirname(path)});
        else if (py::isfile(path))
            out.push_back({VerifyTask::Kind::Crc, path, {}});
    }
    return out;
}

VerifyCounts run_verify(const std::vector<VerifyTask> &tasks, const VerifyEvents &events,
                        const std::atomic<bool> *cancel) {
    const auto cancelled = [&] { return cancel && cancel->load(); };
    const auto report = [&](std::size_t task, const std::string &path, bool ok, const std::string &detail) {
        if (events.result) events.result(task, path, ok, detail);
    };

    // every manifest is read once, before anything is hashed: the total is known from the start
    std::vector<Result<std::vector<ManifestLine>>> manifests;
    std::size_t total = 0;
    for (const VerifyTask &task : tasks) {
        if (task.kind == VerifyTask::Kind::Crc) {
            manifests.emplace_back(std::vector<ManifestLine>{});
            total += 1;
        } else {
            manifests.push_back(read_manifest(task.path));
            total += manifests.back() ? manifests.back()->size() : 1;
        }
    }
    if (total == 0) total = 1;

    VerifyCounts counts;
    std::size_t done = 0;
    const auto count = [&](bool ok) { (ok ? counts.passed : counts.failed)++; };
    for (std::size_t t = 0; t < tasks.size() && !cancelled(); t++) {
        const VerifyTask &task = tasks[t];
        if (task.kind == VerifyTask::Kind::Crc) {
            const auto expected = crc_in_name(py::basename(task.path));
            if (!expected) {
                report(t, task.path, false, "No CRC in filename");
                count(false);
            } else {
                auto actual = compute_crc32(task.path, {}, cancel);
                if (!actual && actual.error().code == Msg::Cancelled) break;
                if (!actual) {
                    report(t, task.path, false, actual.error().text);
                    count(false);
                } else {
                    const std::string want = py::upper_ascii(*expected);
                    report(t, task.path, *actual == want, std::format("Expected {} | Got {}", want, *actual));
                    count(*actual == want);
                }
            }
            if (events.progress) events.progress(++done, total);
            continue;
        }
        if (!manifests[t]) {
            report(t, task.path, false, "Manifest error: " + manifests[t].error().text);
            count(false);
            continue;
        }
        for (const ManifestLine &line : *manifests[t]) {
            if (cancelled()) break;
            const std::string want = py::lower_ascii(line.hash);
            const std::string path = py::join(task.base_dir, line.path);
            if (!py::getsize(path)) { // os.path.exists
                report(t, path, false, "File missing");
                count(false);
            } else {
                auto actual = compute_md5(path, {}, cancel);
                if (!actual && actual.error().code == Msg::Cancelled) break;
                if (!actual) {
                    // an unreadable file ends the manifest, as an exception does in the Python tool
                    report(t, task.path, false, "Manifest error: " + actual.error().text);
                    count(false);
                    break;
                }
                // "…" is U+2026
                report(t, path, *actual == want,
                       std::format("Expected {}\xE2\x80\xA6 | Got {}\xE2\x80\xA6", want.substr(0, 8),
                                   actual->substr(0, 8)));
                count(*actual == want);
            }
            if (events.progress) events.progress(++done, total);
        }
    }
    return counts;
}

} // namespace rtk::crc_tool
