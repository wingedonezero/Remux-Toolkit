// What the renamer reads of a file, through our ffprobe and ffmpeg: its
// streams, its length, a stretch of its audio as samples, one picture of its
// video. Port of python/remux_toolkit/tools/video_renamer/utils/media.py and
// of core/matcher.py's choice of audio stream.
//
// Nothing is written to disk: audio and pictures come through a pipe.

#ifndef RTK_TOOLS_VIDEO_RENAMER_MEDIA_IO_H
#define RTK_TOOLS_VIDEO_RENAMER_MEDIA_IO_H

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rtk::video_renamer {

struct StreamInfo {
    std::int64_t index = 0;
    std::string codec_type;
    std::string language; // the stream's language tag, as written
    std::string title;
};

// The file's streams; none when ffprobe cannot read it.
std::vector<StreamInfo> get_stream_info(const std::string &path, const std::atomic<bool> *cancel);

// The file's length in seconds; nothing when ffprobe gives none above zero.
std::optional<double> get_media_duration(const std::string &path, const std::atomic<bool> *cancel);

// The audio stream to listen to: with a language (lower case), the first
// stream of that language that is not a commentary, else the first of that
// language, else the file's first audio stream. Nothing: no audio.
std::optional<std::int64_t> pick_audio_stream(const std::vector<StreamInfo> &streams, const std::string &language);

struct AudioRequest {
    std::int64_t stream = 0;
    int sample_rate = 48000;
    double start_time = 0;                // seconds into the file
    std::optional<double> duration_limit; // seconds; nothing: to the file's end
    bool mono = true;                     // mixed down to one channel
};
// The stream's sound as 32-bit float samples; nothing when ffmpeg fails or gives none.
std::optional<std::vector<float>> extract_audio(const std::string &path, const AudioRequest &request,
                                                const std::atomic<bool> *cancel);

struct Frame {
    int width = 0, height = 0;
    std::vector<std::uint8_t> rgb; // width * height * 3, rows from the top
};
// The picture at that time; nothing when it cannot be had.
std::optional<Frame> extract_frame(const std::string &path, double seconds, const std::atomic<bool> *cancel);

// The stream brought to what Chromaprint works on, the way the Python tool
// and the fpcalc program do it between them: first to 16 kHz stereo 16-bit
// (the whole stream, or its first 15 minutes when the file runs past 45),
// then that to 11025 Hz mono, of which the first 120 seconds are kept.
struct ChromaprintAudio {
    std::vector<std::int16_t> samples; // 11025 Hz, one channel, at most 120 s
    double duration = 0;               // seconds of the 16 kHz stream
};
std::optional<ChromaprintAudio> extract_chromaprint_audio(const std::string &path, std::int64_t stream,
                                                          const std::atomic<bool> *cancel);

} // namespace rtk::video_renamer

#endif
