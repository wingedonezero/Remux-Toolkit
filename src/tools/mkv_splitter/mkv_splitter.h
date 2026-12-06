// The MKV episode splitter: a file holding several episodes cut into one file
// an episode with mkvmerge --split, at chapters the analysis picks or the
// user ticks, or after timestamps the user types. Port of
// python/remux_toolkit/tools/mkv_splitter/ (mkv_splitter_core.py, and the
// parts of mkv_splitter_gui.py that decide something).
//
// The analysis works on what the file's chapters say; the cutting is
// mkvmerge's (the installed one). Nothing is written but mkvmerge's own
// output, "<name>-split-001.mkv" and on, beside the source: the chapters are
// read from mkvextract's standard output, not from a file it writes.

#ifndef RTK_TOOLS_MKV_SPLITTER_H
#define RTK_TOOLS_MKV_SPLITTER_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/error.h"

namespace rtk::mkv_splitter {

// The modes, as the window lists them.
inline constexpr std::string_view kTimeBased = "Time-based Grouping";
inline constexpr std::string_view kPattern = "Pattern Recognition";
inline constexpr std::string_view kStatGap = "Statistical Gap Analysis";
inline constexpr std::string_view kShortest = "Shortest Chapter Analysis";
inline constexpr std::string_view kEpisodeCount = "Manual Episode Count";
inline constexpr std::string_view kRemoveFromEnd = "Remove Chapters from End";
inline constexpr std::string_view kManualChapters = "Before Chapters (Manual)";
inline constexpr std::string_view kManualTimestamps = "After Timestamps (Manual)";
std::span<const std::string_view> modes();

// "timestamps" for the timestamps mode, "chapters" for every other.
std::string_view split_kind_for_mode(std::string_view mode);

struct TrackInfo {
    std::int64_t id = -1;
    std::string type = "unknown";
    std::string codec = "N/A";
    std::string language = "und";
};
struct Chapter {
    std::string time_start; // "HH:MM:SS.nnnnnnnnn"; empty when the chapter names none
    std::string title;
};
struct MkvInfo {
    std::int64_t duration_ns = 0;
    std::vector<TrackInfo> tracks;
    std::vector<Chapter> chapters; // every chapter of the file, sub-chapters too, in the file's order
};

// What mkvmerge -J printed and the chapters as mkvextract writes them (XML;
// empty or unreadable: no chapters).
Result<MkvInfo> info_from(std::string_view mkvmerge_json, std::string_view chapters_xml);
// Runs both programs on the file.
Result<MkvInfo> get_mkv_info(const std::string &path, const std::atomic<bool> *cancel = nullptr);

struct ChapterRow {
    int num = 0; // mkvmerge's number: the place in the file's chapter list, from 1
    double start_min = 0;
    double duration_min = 0;
    std::string title;
    std::string start_str; // "H:MM:SS.mmm"
};
Result<std::vector<ChapterRow>> build_chapter_rows(const MkvInfo &info);

inline constexpr std::string_view kTimestampHelp =
    "Use HH:MM:SS[.mmm], MM:SS[.mmm], or a number with a unit (90s, 1500ms). A bare number is rejected on "
    "purpose - '90' could mean seconds or minutes.";

// One typed timestamp as mkvmerge's "HH:MM:SS.nnnnnnnnn" and in seconds. The
// error's text says what is wrong with it.
Result<std::pair<std::string, double>> normalize_timestamp(std::string_view token);

struct TimestampList {
    std::vector<std::string> stamps; // ascending, none twice
    std::vector<double> seconds;
    std::vector<std::string> warnings;
};
// A list separated by commas, semicolons or line ends. One entry that cannot
// be read fails the whole list.
Result<TimestampList> parse_timestamp_list(std::string_view text);

struct Params {
    std::string mode = std::string(kTimeBased);
    double min_duration = 15.0;    // minutes: a chapter longer than this is main content
    int num_episodes = 2;          // episodes expected; in "Remove Chapters from End", the chapters to remove
    double target_duration = 23.0; // minutes an episode runs
    std::vector<int> manual_chapters;
    std::string manual_timestamps;
};
struct Analysis {
    std::string log;
    // Chapter numbers to split before, or (timestamps mode) timestamps to split after, as mkvmerge takes them.
    std::vector<std::string> split_points;
};
Result<Analysis> analyze_chapters(const MkvInfo &info, const Params &params);

struct TrackMod {
    std::int64_t tid = 0;
    std::string language;
};
// The command as one line of text (what the window shows, and what Copy
// copies): the output is "<name>-split.mkv" beside the source, which
// mkvmerge numbers -001, -002 and on.
std::string generate_mkvmerge_command(const std::string &input_path, const std::vector<std::string> &split_points,
                                      const std::vector<TrackMod> &track_mods,
                                      std::string_view split_kind = "chapters");

// shlex.split(text): a command line as its words.
Result<std::vector<std::string>> shlex_split(std::string_view text);

// The target episode length as typed ("23:40", "23", "23.5") in minutes, and
// minutes as "mm:ss".
Result<double> parse_target_duration(std::string_view text);
std::string format_target_duration(double minutes);

// What the log says when paths are dropped on the path box.
std::string drop_notes(const std::vector<std::string> &paths, std::string_view mode);

// The .mkv files of a folder (not of its sub-folders), by name.
std::vector<std::string> mkv_files_in(const std::string &folder);

using Line = std::function<void(const std::string &)>;

// Runs a command line, handing over what it prints line by line (a line ends
// at "\n", "\r" or "\r\n"; each is stripped). Gives its exit code (minus the
// signal's number when a signal ended it), or nothing when it was cancelled
// (the program is killed). An error: the command could not be run.
Result<std::optional<int>> run_command_line(const std::string &command, const Line &line,
                                            const std::atomic<bool> *cancel = nullptr);

// "Remove Chapters from End" over many files.
struct BatchPlan {
    std::string log;
    std::vector<std::pair<std::string, std::string>> commands; // file, its command
};
Result<BatchPlan> analyze_batch(const std::vector<std::string> &files, int chapters_to_remove,
                                const std::atomic<bool> *cancel = nullptr);
// Runs a batch's commands one after the other. 0 when all ended well, 1 when
// one did not; nothing when cancelled.
std::optional<int> run_batch(const std::vector<std::pair<std::string, std::string>> &commands, const Line &line,
                             const std::atomic<bool> *cancel = nullptr);

} // namespace rtk::mkv_splitter

#endif
