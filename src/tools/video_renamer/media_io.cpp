#include "tools/video_renamer/media_io.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <thread>

#include <sys/socket.h>
#include <unistd.h>

#include <json.hpp>

#include "base/process.h"
#include "base/pytext.h"
#include "media/chromaprint.h"
#include "media/tools.h"

namespace rtk::video_renamer {

namespace {

using nlohmann::json;

struct Ran {
    bool ok = false;
    std::string out;
};

// Runs our ffmpeg or ffprobe. Standard output is kept, or handed to on_bytes
// as it comes; input: bytes written to its standard input.
Ran run(std::string_view program, std::vector<std::string> args, const std::atomic<bool> *cancel,
        const std::function<void(std::string_view)> &on_bytes = {}, std::string_view input = {}) {
    Ran ran;
    const auto path = media::our_program(program);
    if (!path) return ran;
    args.insert(args.begin(), *path);
    ProcessOptions options;
    options.on_stdout_bytes = on_bytes ? on_bytes : [&ran](std::string_view bytes) { ran.out += bytes; };
    options.on_stderr_line = [](std::string_view) {};
    options.cancel = cancel;
    std::thread writer;
    if (!input.empty())
        options.on_stdin = [&writer, input](int fd) {
            // on a thread of its own: the program reads and writes at once
            writer = std::thread([fd, input] {
                std::size_t sent = 0;
                while (sent < input.size()) {
                    const ssize_t n = ::send(fd, input.data() + sent, input.size() - sent, MSG_NOSIGNAL);
                    if (n <= 0) break; // the program has what it wanted and is gone
                    sent += static_cast<std::size_t>(n);
                }
                ::close(fd);
            });
        };
    const auto status = run_process(args, options);
    if (writer.joinable()) writer.join();
    ran.ok = status && status->ok();
    return ran;
}

std::string map_arg(std::int64_t stream) {
    return std::format("0:{}", stream);
}

template <class T> std::vector<T> samples_of(const std::string &bytes) {
    std::vector<T> out(bytes.size() / sizeof(T));
    if (!out.empty()) std::memcpy(out.data(), bytes.data(), out.size() * sizeof(T));
    return out;
}

} // namespace

std::vector<StreamInfo> get_stream_info(const std::string &path, const std::atomic<bool> *cancel) {
    std::vector<StreamInfo> streams;
    const Ran ran = run("ffprobe", {"-v", "quiet", "-print_format", "json", "-show_streams", path}, cancel);
    if (!ran.ok) return streams;
    const json data = json::parse(ran.out, nullptr, /*allow_exceptions=*/false);
    if (!data.is_object() || !data.contains("streams") || !data["streams"].is_array()) return streams;
    for (const json &s : data["streams"]) {
        if (!s.is_object()) continue;
        StreamInfo info;
        const auto text = [](const json &in, const char *key) {
            const auto found = in.find(key);
            return found != in.end() && found->is_string() ? found->get<std::string>() : std::string();
        };
        if (const auto i = s.find("index"); i != s.end() && i->is_number_integer()) info.index = i->get<std::int64_t>();
        info.codec_type = text(s, "codec_type");
        if (const auto tags = s.find("tags"); tags != s.end() && tags->is_object()) {
            info.language = text(*tags, "language");
            info.title = text(*tags, "title");
        }
        streams.push_back(std::move(info));
    }
    return streams;
}

std::optional<double> get_media_duration(const std::string &path, const std::atomic<bool> *cancel) {
    const Ran ran = run("ffprobe", {"-v", "quiet", "-print_format", "json", "-show_format", path}, cancel);
    if (!ran.ok) return std::nullopt;
    const json data = json::parse(ran.out, nullptr, false);
    if (!data.is_object() || !data.contains("format") || !data["format"].is_object()) return std::nullopt;
    const json &format = data["format"];
    const auto found = format.find("duration");
    if (found == format.end()) return std::nullopt;
    const auto value = found->is_string()   ? py::to_float(found->get<std::string>())
                       : found->is_number() ? std::optional<double>(found->get<double>())
                                            : std::nullopt;
    return value && *value > 0 ? value : std::nullopt;
}

std::optional<std::int64_t> pick_audio_stream(const std::vector<StreamInfo> &streams, const std::string &language) {
    std::vector<const StreamInfo *> audio;
    for (const StreamInfo &s : streams)
        if (s.codec_type == "audio") audio.push_back(&s);
    if (audio.empty()) return std::nullopt;
    if (language.empty()) return audio.front()->index;
    const StreamInfo *commentary = nullptr;
    for (const StreamInfo *s : audio) {
        if (py::lower(s->language) != language) continue;
        if (py::lower(s->title).find("commentary") == std::string::npos) return s->index;
        if (!commentary) commentary = s;
    }
    return commentary ? commentary->index : audio.front()->index; // no stream of that language: the first
}

std::optional<std::vector<float>> extract_audio(const std::string &path, const AudioRequest &request,
                                                const std::atomic<bool> *cancel) {
    std::vector<std::string> args = {"-nostdin",
                                     "-v",
                                     "error",
                                     "-ss",
                                     py::repr_float(request.start_time),
                                     "-i",
                                     path,
                                     "-map",
                                     map_arg(request.stream)};
    if (request.mono) args.insert(args.end(), {"-ac", "1"});
    args.insert(args.end(), {"-ar", std::to_string(request.sample_rate)});
    // before the output's name, where ffmpeg heeds it (the Python tool put it after, where it is ignored)
    if (request.duration_limit) args.insert(args.end(), {"-t", py::repr_float(*request.duration_limit)});
    args.insert(args.end(), {"-f", "f32le", "-"});
    const Ran ran = run("ffmpeg", args, cancel);
    if (!ran.ok || ran.out.size() < sizeof(float)) return std::nullopt;
    return samples_of<float>(ran.out);
}

std::optional<Frame> extract_frame(const std::string &path, double seconds, const std::atomic<bool> *cancel) {
    const Ran probe = run(
        "ffprobe",
        {"-v", "error", "-select_streams", "v:0", "-show_entries", "stream=width,height", "-of", "csv=s=x:p=0", path},
        cancel);
    if (!probe.ok) return std::nullopt;
    const std::string size = py::strip(probe.out);
    const std::size_t x = size.find('x');
    if (x == std::string::npos || size.find('x', x + 1) != std::string::npos) return std::nullopt;
    Frame frame;
    try {
        frame.width = std::stoi(size.substr(0, x));
        frame.height = std::stoi(size.substr(x + 1));
    } catch (const std::exception &) {
        return std::nullopt;
    }
    if (frame.width <= 0 || frame.height <= 0) return std::nullopt;
    Ran ran = run("ffmpeg",
                  {"-nostdin", "-v", "error", "-ss", py::repr_float(seconds), "-i", path, "-frames:v", "1", "-f",
                   "image2pipe", "-vcodec", "rawvideo", "-pix_fmt", "rgb24", "-"},
                  cancel);
    const std::size_t bytes = static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height) * 3;
    if (!ran.ok || ran.out.size() != bytes) return std::nullopt;
    frame.rgb.assign(ran.out.begin(), ran.out.end());
    return frame;
}

std::optional<ChromaprintAudio> extract_chromaprint_audio(const std::string &path, std::int64_t stream,
                                                          const std::atomic<bool> *cancel) {
    constexpr int kRate = 16000, kChannels = 2;
    constexpr std::size_t kBytesPerSecond = kRate * kChannels * sizeof(std::int16_t);
    // fpcalc reads no more than its first 120 seconds; a little more is kept so its resampler has its tail
    constexpr std::size_t kKeep = 125 * kBytesPerSecond;

    std::vector<std::string> first = {"-nostdin", "-v", "error", "-i", path, "-map", map_arg(stream)};
    if (const auto duration = get_media_duration(path, cancel); duration && *duration > 2700) // past 45 minutes: 15
        first.insert(first.end(), {"-t", "900"});
    first.insert(first.end(), {"-ac", std::to_string(kChannels), "-ar", std::to_string(kRate), "-f", "s16le", "-"});
    std::string head;
    std::size_t total = 0;
    const Ran one = run("ffmpeg", first, cancel, [&](std::string_view bytes) {
        total += bytes.size();
        if (head.size() < kKeep) head.append(bytes.substr(0, kKeep - head.size()));
    });
    if (!one.ok || total == 0) return std::nullopt;

    // what fpcalc's own reader does with that stream before Chromaprint sees it
    const int rate = media::chromaprint_sample_rate();
    const Ran two = run("ffmpeg",
                        {"-v", "error", "-f", "s16le", "-ar", std::to_string(kRate), "-ac", std::to_string(kChannels),
                         "-i", "-", "-ac", "1", "-ar", std::to_string(rate), "-f", "s16le", "-"},
                        cancel, {}, head);
    if (!two.ok) return std::nullopt;
    ChromaprintAudio audio;
    audio.samples = samples_of<std::int16_t>(two.out);
    audio.samples.resize(
        std::min<std::size_t>(audio.samples.size(), static_cast<std::size_t>(120) * static_cast<std::size_t>(rate)));
    audio.duration = static_cast<double>(total) / static_cast<double>(kBytesPerSecond);
    return audio;
}

} // namespace rtk::video_renamer
