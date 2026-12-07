// The video episode renamer: files of a "remux" folder (to be renamed) are
// matched to the correctly named files of a "reference" folder by what is in
// them, and take the reference's name. Port of
// python/remux_toolkit/tools/video_renamer/.
//
// A mode is one way of telling that two files hold the same episode:
//
//   correlation        20 pieces of the audio cross-correlated (in the GPU
//                      worker). The reference's pieces against the pieces at
//                      the same times of the remux.
//   chromaprint        Chromaprint fingerprints of the audio's first two
//                      minutes, compared bit by bit.
//   peak_matcher,      the loud spots of two minutes of the audio's
//   invariant_matcher  spectrogram, paired into hashes (features.h)
//   mfcc               13 numbers describing two minutes of the audio's tone
//   phash              perceptual hashes of 25 pictures of the video
//
// The peak and MFCC modes listen to two minutes of one channel, as the
// Python code meant to: there the limit was ignored and a stereo track was
// read as if it were one channel (maintainer's decision, docs/TOOLS.md).
//
// Not here, on the maintainer's word (docs/TOOLS.md): Panako, VideoHash (it
// fails on every file in the Python app as installed) and Scene Detection.
//
// Nothing is written to disk but the renames themselves.

#ifndef RTK_TOOLS_VIDEO_RENAMER_H
#define RTK_TOOLS_VIDEO_RENAMER_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/error.h"

namespace rtk::video_renamer {

struct Mode {
    std::string_view id;    // "correlation"
    std::string_view title; // "Correlation (Audio)", as the window lists it
    bool audio;             // listens (the language matters) or looks
};
std::span<const Mode> modes();
// The mode of that title or id; nullptr when there is none.
const Mode *find_mode(std::string_view title_or_id);

struct Settings {
    std::string mode = "correlation";
    std::string language;            // of the audio stream to use, e.g. "jpn"; empty: the first audio stream
    double threshold = 0.75;         // a match scores at least this
    int num_workers = 8;             // files analysed at once
    int analysis_start_percent = 15; // how far into a file the analysed stretch starts
    int chromaprint_algorithm = 2;   // fpcalc's -algorithm, 1 to 5
};

struct Match {
    std::string ref; // the reference file
    double score = 0;
    std::string info;
};

struct Events {
    std::function<void(const std::string &message, int percent)> progress;
    // A remux file and the references it was held against, best first; none: nothing to hold it against.
    std::function<void(const std::string &remux, const std::vector<Match> &matches)> match_list;
    // A reference two or more remux files were matched to: at most one of them
    // can be right, so none is to be renamed without a look. After their
    // match_lists. (Not in the correlation mode, where a reference is taken once.)
    std::function<void(const std::string &ref, const std::vector<std::string> &remuxes)> contested_ref;
    // A reference file no remux file took.
    std::function<void(const std::string &ref)> unused_ref;
};

// What is remembered of files between runs (their streams, their
// fingerprints), so a second run with another mode or threshold does not
// read them again. It lives as long as the tool's page; clear() empties it.
class Cache;
std::shared_ptr<Cache> make_cache();
void clear(Cache &cache);

// The video files of a folder and its sub-folders (.mkv .mp4 .avi .mov .ts
// .m2ts), sorted.
std::vector<std::string> video_files(const std::string &folder);

// Matches every remux file. Events come from the calling thread. An error:
// the run could not be carried through (the GPU worker failed); it has been
// said as the last progress message too.
Result<void> run_matching(const std::vector<std::string> &references, const std::vector<std::string> &remuxes,
                          const Settings &settings, Cache &cache, const Events &events,
                          const std::atomic<bool> *cancel = nullptr);

// The new path of a remux file matched to a reference: the reference's name
// with the remux file's own extension, in the remux file's folder.
std::string renamed_path(const std::string &remux, const std::string &reference);

struct RenameOutcome {
    std::size_t renamed = 0;
    std::vector<std::string> errors; // one line a file that was not renamed
};
// Renames each (from, to). A file is never renamed onto one that is there.
RenameOutcome rename_files(const std::vector<std::pair<std::string, std::string>> &renames);

// ---- the modes' parts, for the command line and the tests ----

// correlation: the 20 start times (seconds) of the pieces of a file that long; none when it is too short.
std::vector<double> correlation_chunk_times(double duration_seconds);

// chromaprint: a file's fingerprint (the seconds it stands for, the raw fingerprint).
struct ChromaprintFingerprint {
    double duration = 0;
    std::vector<std::uint32_t> values;
};
// How alike two are, 0 to 1.
double compare_chromaprint(const ChromaprintFingerprint &ref, const ChromaprintFingerprint &remux);

} // namespace rtk::video_renamer

#endif
