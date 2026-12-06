// MKV Lossless Keeper: chosen lossy audio track types removed from MKV files,
// audio and subtitle tracks filtered by language, the container title
// cleared. Port of
// python/remux_toolkit/tools/mkv_lossless_keeper/mkv_lossless_keeper_core.py.
//
// The work is mkvmerge's (the installed one): the tracks to keep are named
// with --audio-tracks / --subtitle-tracks, as unchecking a track in
// MKVToolNix's own window does. The output goes beside the source as
// "Name (1).mkv", and is read back afterwards and held against the plan.
//
// Lossless audio (TrueHD, DTS-HD MA, FLAC, PCM, ALAC, WavPack) and any codec
// not known here is never removed by codec; only the language filter can
// leave it out. A file is skipped rather than left without audio.

#ifndef RTK_TOOLS_MKV_LOSSLESS_KEEPER_H
#define RTK_TOOLS_MKV_LOSSLESS_KEEPER_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rtk::mkv_lossless_keeper {

// A kind of track that can be chosen for removal: its key (a setting's
// name), what the window calls it, and whether it starts checked.
struct Category {
    std::string_view key;
    std::string_view label;
    bool checked;
};
std::span<const Category> audio_categories();
std::span<const Category> subtitle_categories();
inline constexpr std::string_view kLosslessLabel =
    "TrueHD / DTS-HD MA / FLAC / PCM / ALAC (lossless — never removed by codec)";

// The category of a track by mkvmerge's codec name and codec id, or "" when
// it is lossless or not known (never removed by codec).
std::string classify_audio(std::string_view codec, std::string_view codec_id);
std::string classify_subtitle(std::string_view codec, std::string_view codec_id);

// "eng, jpn; spa" -> {"eng", "jpn", "spa"}, lower case.
std::vector<std::string> parse_lang_list(std::string_view text);

struct Track {
    std::int64_t tid = 0;
    std::string codec;
    std::string codec_id;
    std::string language;  // "und" when the file names none
    std::string lang_ietf;
    std::string name;
    std::string category;  // "" = never removed by codec
};

struct FileAnalysis {
    std::string path;
    std::vector<Track> audio;
    std::vector<Track> subs;
    int n_video = 0;
    std::string title; // the container's title (what MakeMKV fills in)
    std::string error;
};

struct Filters {
    std::set<std::string> audio_remove_cats;
    std::vector<std::string> audio_keep_langs; // as parse_lang_list gives them; empty = every language
    std::set<std::string> sub_remove_cats;
    std::vector<std::string> sub_keep_langs;
    bool keep_und = true; // a language filter keeps tracks that name no language
    bool clear_title = false;

    bool is_noop() const {
        return audio_remove_cats.empty() && audio_keep_langs.empty() && sub_remove_cats.empty() &&
               sub_keep_langs.empty() && !clear_title;
    }
};

struct Plan {
    std::vector<Track> keep_audio, remove_audio, keep_subs, remove_subs;
    bool clear_title = false;
    std::optional<std::string> skip; // why the file is left alone
};

// What mkvmerge -J printed, as an analysis of the file.
FileAnalysis analysis_from_json(const std::string &path, std::string_view json_text);
// Runs mkvmerge -J on the file.
FileAnalysis analyze_file(const std::string &path, const std::atomic<bool> *cancel = nullptr);

Plan plan_for_file(const FileAnalysis &analysis, const Filters &filters);

// "Name (1).mkv" beside the source, the first number not taken.
std::string next_output_path(const std::string &source);

// The mkvmerge command of a plan. A track type that loses nothing gets no option.
std::vector<std::string> build_command(const FileAnalysis &analysis, const Plan &plan, const std::string &out_path);

// The output read back and held against the plan: what is wrong, or nothing.
std::vector<std::string> verify_output(const FileAnalysis &source, const std::string &out_path, const Plan &plan,
                                       const std::atomic<bool> *cancel = nullptr);

struct FileResult {
    std::string path;
    std::string status; // "success", "skipped", "error", "verify-failed"
    std::string detail;
};
struct ProcessEvents {
    std::function<void(const std::string &line)> log;
    std::function<void(std::size_t done, std::size_t total)> progress;         // files
    std::function<void(int percent, const std::string &name)> file_progress; // the file mkvmerge is on
};
// Every file in turn: planned, muxed, read back. When cancel is set the
// running mkvmerge is stopped, its output removed, and the files left are
// reported as skipped.
std::vector<FileResult> run_process(const std::vector<FileAnalysis> &analyses, const Filters &filters,
                                    const ProcessEvents &events, const std::atomic<bool> *cancel = nullptr);

// What dropped paths become: a folder gives every .mkv under it, a .mkv file itself.
std::vector<std::string> mkv_files(const std::vector<std::string> &paths);

} // namespace rtk::mkv_lossless_keeper

#endif
