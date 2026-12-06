// TMM Cleaner: what TinyMediaManager / Kodi leave beside the media (artwork,
// .nfo files, optionally subtitles) found and removed. Port of
// python/remux_toolkit/tools/tmm_cleaner/tmm_cleaner_core.py.
//
// It is a delete list, not a keep list: a file is only ever marked when its
// extension is one of those named below. Everything else is kept: the media,
// .txt files and files without an extension (disc notes) whatever is asked.
//
// Deletion is permanent: files are removed, not sent to the trash.

#ifndef RTK_TOOLS_TMM_CLEANER_H
#define RTK_TOOLS_TMM_CLEANER_H

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "base/error.h"

namespace rtk::tmm_cleaner {

struct Options {
    bool recurse = true;     // sub-folders too (TV seasons)
    bool del_images = true;  // .jpg .jpeg .png .tbn .webp .gif .bmp
    bool del_nfo = true;     // .nfo
    bool del_subs = false;   // .srt .sub .ass .ssa .idx .vtt .smi
};

struct Entry {
    std::string path;    // the file
    std::string rel;     // its path from the scanned folder
    std::uint64_t size = 0;
    std::string reason;  // "artwork", "nfo", "subtitle"
    bool checked = true; // checked: it will be deleted
};

// Why a file of that name would be deleted ("artwork", "nfo", "subtitle"),
// or "" when it is kept.
std::string classify(std::string_view filename, const Options &options);

// What the reason is called in the list: "artwork / poster", ".nfo metadata", "subtitle".
std::string reason_label(std::string_view reason);

// "512 B", "1.5 MB": by 1024, one decimal, whole bytes, nothing above TB.
std::string human_size(std::uint64_t bytes);

// The files of the folder that would be deleted, sorted by their path from
// the folder without regard to case. Links are never listed, and folders
// reached through a link never entered.
std::vector<Entry> scan_folder(const std::string &folder, const Options &options);

// Removes one file for good. The error's text is Python's for the failure.
Result<void> remove_file(const std::string &path);

// Removes the empty folders under root (never root itself), deepest first, so
// a folder left holding only empty folders goes too. Gives how many went.
int remove_empty_dirs(const std::string &root);

} // namespace rtk::tmm_cleaner

#endif
