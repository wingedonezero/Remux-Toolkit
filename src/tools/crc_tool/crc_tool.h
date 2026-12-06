// The CRC/MD5 integrity tool. Port of python/remux_toolkit/tools/crc_tool/
// (crc_tool_core.py, and the parts of crc_tool_gui.py that decide something).
//
//   CRC append   a file's CRC-32 put in its name, FileBot's way:
//                "File.mkv" -> "File (ABCD1234).mkv"
//   MD5 manifest every file of a folder hashed, written as <folder>.md5 in
//                the folder: "<md5> *<path from the folder>" a line
//   Verify       a file's CRC-32 held against the one in its name; every
//                line of a manifest held against the file it names
//
// No Qt here: the work is plain functions that report through callbacks,
// from whatever thread calls them. `cancel`, where given, is looked at
// between files and while a file is read.

#ifndef RTK_TOOLS_CRC_TOOL_H
#define RTK_TOOLS_CRC_TOOL_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/error.h"

namespace rtk::crc_tool {

using Percent = std::function<void(int)>;

// A file's CRC-32 as 8 upper-case hex digits, its MD5 as 32 lower-case ones.
// The file is read a megabyte at a time; `progress` gets the percent read
// after each piece. An error's text is Python's for the same failure
// ("[Errno 2] No such file or directory: '...'").
Result<std::string> compute_crc32(const std::string &path, const Percent &progress = {},
                                  const std::atomic<bool> *cancel = nullptr);
Result<std::string> compute_md5(const std::string &path, const Percent &progress = {},
                                const std::atomic<bool> *cancel = nullptr);

// "File (ABCD1234).mkv" -> "File.mkv": a CRC at the end of the name (before
// the extension) removed, with the space before it. Only the last one.
std::string strip_crc_from_name(std::string_view name);
// "File.mkv" -> "File (ABCD1234).mkv"; a CRC already there is replaced.
std::string append_crc_to_name(std::string_view name, std::string_view crc);
// The CRC a name carries, as written (either case): "(ABCD1234)" at the end
// of the name or right before its extension.
std::optional<std::string> crc_in_name(std::string_view name);

// "1.5 MB": by 1024, one decimal, up to PB.
std::string format_size(std::uint64_t bytes);

// A manifest line "<32 hex digits> [*]<path>", already stripped of the
// whitespace around it: (hash as written, path), or nothing.
struct ManifestLine {
    std::string hash;
    std::string path;
};
std::optional<ManifestLine> parse_manifest_line(std::string_view line);

// ---- CRC append ----

struct AppendRow {
    int row = 0; // the caller's own number for the file (its table row)
    std::string path;
};
struct AppendEvents {
    std::function<void(int row, int percent)> progress;
    // crc: the file's CRC-32. new_name is the name with it; when renaming is
    // on and the name was not that already, the file has it now.
    std::function<void(int row, const std::string &old_name, const std::string &new_name, const std::string &crc)> done;
    std::function<void(int row, const std::string &error)> error;
};
// Every row in turn. A file that fails is reported and the next one goes on.
void run_append(const std::vector<AppendRow> &rows, bool rename, const AppendEvents &events,
                const std::atomic<bool> *cancel = nullptr);

// ---- MD5 manifest ----

// How many files the folder holds, folders under it included (what the page
// says when a folder is chosen).
std::size_t count_files(const std::string &folder);

struct ManifestEvents {
    // index: the file's place in the run, from 0; name: its path from the folder
    std::function<void(std::size_t index, int percent, const std::string &name)> progress;
};
struct ManifestResult {
    std::string manifest_path;
    std::size_t files = 0;
    std::uint64_t bytes = 0;
};
// Hashes every file under the folder (folders first to last by name, a
// folder's own files before its sub-folders'; existing .md5 files left out)
// and writes the manifest when all are done. Nothing is written when a file
// fails or the run is cancelled (Msg::Cancelled).
Result<ManifestResult> run_manifest(const std::string &folder, const ManifestEvents &events,
                                    const std::atomic<bool> *cancel = nullptr);

// ---- Verify ----

struct VerifyTask {
    enum class Kind { Crc, Md5 };
    Kind kind = Kind::Crc;
    std::string path;     // the file (Crc) or the manifest (Md5)
    std::string base_dir; // Md5: the folder its paths start from
};
// What dropped or chosen paths become: a folder gives every manifest and
// every file with a CRC in its name under it, a .md5 file is a manifest, any
// other file is a file to check.
std::vector<VerifyTask> verify_tasks(const std::vector<std::string> &paths);

struct VerifyEvents {
    // task: the task's place in the list. A Crc task reports once; an Md5
    // task once for every line of its manifest (path: the file of that line).
    std::function<void(std::size_t task, const std::string &path, bool ok, const std::string &detail)> result;
    std::function<void(std::size_t done, std::size_t total)> progress;
};
struct VerifyCounts {
    std::size_t passed = 0;
    std::size_t failed = 0;
};
VerifyCounts run_verify(const std::vector<VerifyTask> &tasks, const VerifyEvents &events,
                        const std::atomic<bool> *cancel = nullptr);

} // namespace rtk::crc_tool

#endif
