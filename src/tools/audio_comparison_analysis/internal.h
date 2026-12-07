// What the tool's files share: a decoded track, and what its file says of it.

#ifndef RTK_TOOLS_AUDIO_COMPARISON_INTERNAL_H
#define RTK_TOOLS_AUDIO_COMPARISON_INTERNAL_H

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "base/file_map.h"
#include "tools/audio_comparison_analysis/audio_comparison_analysis.h"
#include "tools/audio_comparison_analysis/dsp.h"

namespace rtk::audio_comparison_analysis {

// What ffprobe says of one audio track.
struct Described {
    Track track;
    std::string codec_name, codec_long_name, profile, layout;
    int sample_rate = 0;
    std::optional<double> bit_rate;   // bits a second
    std::optional<double> duration_s; // of the track, not of the file it is in with others
    std::optional<double> bytes;      // of the track
    bool alone = false;               // the only stream of its file
};
rtk::Result<Described> describe(const Source &source, const std::atomic<bool> *cancel);

// A track's samples, mapped from a file that is already gone from the folder.
struct Sound {
    std::optional<MappedFile> file;
    std::vector<Channel> channels;
    std::size_t size = 0; // samples a channel
    int sample_rate = 0;
    int decode_errors = 0;
    std::vector<float> mono;
};
rtk::Result<Sound> decode(const Source &source, const Described &described, int sample_rate,
                          const std::string &temp_folder, const std::atomic<bool> *cancel);

// The parts of the track (of ten) that cannot be decoded without errors.
std::vector<Range> damaged_regions(const Source &source, const Described &described, double duration_s,
                                   const std::atomic<bool> *cancel);

// The volume tag of an AC-3 or E-AC-3 track's first frame, in dB (-1 to -31).
std::optional<int> read_dialnorm(const Source &source, const Described &described, const std::atomic<bool> *cancel);

// "FL", "FR", "FC", "LFE", ... and which channel each is.
std::map<std::string, std::size_t> channel_map(const std::string &layout, std::size_t channels);

int count_decoder_errors(std::string_view line, bool &last_was_error);

std::optional<bool> is_lossless_codec(const std::string &codec, const std::string &profile);

// How the scores are made of what was measured (score.cpp).
void score_first(Result &r, const Settings &s, double mean_abs_diff_db);
void score_together(std::vector<Result> &results, const Settings &s);

} // namespace rtk::audio_comparison_analysis

#endif
