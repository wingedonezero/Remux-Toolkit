// The media comparator: are the streams of two files the same? Each stream
// is hashed (MD5) one of four ways and the hashes of one file looked for in
// the other. Port of python/remux_toolkit/tools/media_comparator/.
//
//   Compare Streams           every stream, or those of one kind
//   Aligned Audio Comparison  the audio streams decoded, one file's leading
//                             silence trimmed off first, then hashed. From
//                             the Python tool's first version (commit
//                             114a22f): the method is empty in the tree as
//                             it stands.
//
// "Analyze Container Delay" is not ported (docs/TOOLS.md).
//
// The hashing is our own ffmpeg's and ffprobe's (never the machine's), run
// with the Python tool's arguments. Nothing is written to disk: a stream
// hashed raw is hashed as it comes out of ffmpeg, not held whole.

#ifndef RTK_TOOLS_MEDIA_COMPARATOR_H
#define RTK_TOOLS_MEDIA_COMPARATOR_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/error.h"

namespace rtk::media_comparator {

// Whether our ffmpeg and ffprobe are next to the app; the error says which is not.
Result<void> check_programs();

struct Stream {
    std::int64_t index = 0;
    std::string codec_type; // "video", "audio", "subtitle"; empty when ffprobe names none
    std::string codec_name; // empty when ffprobe names none
};
// ffprobe's streams of the file. The error's text is what the report shows.
Result<std::vector<Stream>> get_stream_info(const std::string &path, const std::atomic<bool> *cancel = nullptr);

// The four ways to hash a stream, as the window lists them.
inline constexpr std::string_view kStreamCopy = "Stream Copy";         // the packets as they are (ffmpeg's hash muxer)
inline constexpr std::string_view kFullDecode = "Full Decode";         // what they decode to
inline constexpr std::string_view kStreamhash = "Streamhash Muxer";    // the packets, by ffmpeg's streamhash muxer
inline constexpr std::string_view kRawInMemory = "Raw In-Memory Hash"; // the stream written out raw, hashed as it comes
std::span<const std::string_view> methods();

// A stream's MD5 by that method. codec_name: needed for the raw method (it
// names the raw format). The error's text is what the report shows.
Result<std::string> hash_stream(std::string_view method, const std::string &path, std::int64_t index,
                                std::string_view codec_name, const std::atomic<bool> *cancel = nullptr);

struct CompareParams {
    std::string file1, file2;
    std::string method = std::string(kStreamCopy);
    std::string stream_type; // "video", "audio", "subtitle"; empty: every stream
};
// The report, line by line; nothing when it was stopped. progress: percent.
std::optional<std::vector<std::string>> run_comparison(const CompareParams &params,
                                                       const std::function<void(int)> &progress = {},
                                                       const std::atomic<bool> *cancel = nullptr);

// How long the stream is silent at its very start, in milliseconds, looking
// at its first window_ms (ffmpeg's silencedetect filter).
int measure_leading_silence_ms(const std::string &path, std::int64_t index, int window_ms = 3000, int noise_db = -50,
                               int min_gap_ms = 50, const std::atomic<bool> *cancel = nullptr);

// The MD5 of the stream decoded, after trim_start_sec is cut off its start
// and (when given) it is brought to that sample rate and channel count.
Result<std::string> hash_decoded_with_filters(const std::string &path, std::int64_t index, double trim_start_sec,
                                              std::optional<int> sample_rate, std::optional<int> channels,
                                              const std::atomic<bool> *cancel = nullptr);

struct AlignParams {
    std::string file1, file2;
    int idx1 = 0, idx2 = 0;    // the audio stream of each file the silence is measured on
    bool auto_detect = true;   // work the offset out from the leading silence
    bool trim_file1 = true;    // the file the offset is trimmed from (auto-detect may choose the other)
    int offset_ms = 0;         // the offset when not detected
    std::optional<int> sample_rate = 48000;
    std::optional<int> channels;
    int window_ms = 3000;
    int noise_db = -50;
    int min_gap_ms = 50;
};
std::optional<std::vector<std::string>> run_aligned_audio(const AlignParams &params,
                                                          const std::atomic<bool> *cancel = nullptr);

} // namespace rtk::media_comparator

#endif
