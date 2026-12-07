// Reading a track: what its file says of it, its samples, its volume tag.

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <memory>

#include <json.hpp>

#include "base/folders.h"
#include "base/process.h"
#include "base/pyos.h"
#include "base/pytext.h"
#include "media/tools.h"
#include "tools/audio_comparison_analysis/internal.h"

namespace rtk::audio_comparison_analysis {

namespace {

using nlohmann::json;

struct Ran {
    bool ok = false;
    std::string out;
    int errors = 0; // lines of standard error that are a decoder's
};

Ran run(std::string_view program, std::vector<std::string> args, const std::atomic<bool> *cancel) {
    Ran ran;
    const auto path = media::our_program(program);
    if (!path) return ran;
    args.insert(args.begin(), *path);
    bool last_was_error = false;
    ProcessOptions options;
    options.on_stdout_bytes = [&](std::string_view bytes) { ran.out += bytes; };
    options.on_stderr_line = [&](std::string_view line) { ran.errors += count_decoder_errors(line, last_was_error); };
    options.cancel = cancel;
    const auto status = run_process(args, options);
    ran.ok = status && status->ok();
    return ran;
}

std::string text_of(const json &in, const char *key) {
    const auto found = in.find(key);
    return found != in.end() && found->is_string() ? found->get<std::string>() : std::string();
}
std::optional<double> number_of(const json &in, const char *key) {
    const auto found = in.find(key);
    if (found == in.end()) return std::nullopt;
    if (found->is_number()) return found->get<double>();
    return found->is_string() ? py::to_float(found->get<std::string>()) : std::nullopt;
}
// "00:23:41.440000000"
std::optional<double> clock_of(const std::string &text) {
    int hours = 0, minutes = 0;
    double seconds = 0;
    if (std::sscanf(text.c_str(), "%d:%d:%lf", &hours, &minutes, &seconds) != 3) return std::nullopt;
    return hours * 3600.0 + minutes * 60.0 + seconds;
}
// A tag by its name, with or without a language after it ("BPS", "BPS-eng").
std::string tag_of(const json &stream, std::string_view name) {
    const auto tags = stream.find("tags");
    if (tags == stream.end() || !tags->is_object()) return {};
    for (const auto &[key, value] : tags->items())
        if ((key == name || key.starts_with(std::string(name) + "-")) && value.is_string())
            return value.get<std::string>();
    return {};
}

std::vector<Described> describe_all(const std::string &path, const std::atomic<bool> *cancel) {
    const Ran ran =
        run("ffprobe", {"-v", "error", "-print_format", "json", "-show_streams", "-show_format", path}, cancel);
    const json data = json::parse(ran.out, nullptr, false);
    std::vector<Described> out;
    if (!ran.ok || !data.is_object() || !data.contains("streams") || !data["streams"].is_array()) return out;
    const bool alone = data["streams"].size() == 1;
    const json format = data.value("format", json::object());
    for (const json &s : data["streams"]) {
        if (text_of(s, "codec_type") != "audio") continue;
        Described d;
        d.alone = alone;
        d.codec_name = text_of(s, "codec_name");
        d.codec_long_name = text_of(s, "codec_long_name");
        d.profile = text_of(s, "profile");
        d.layout = text_of(s, "channel_layout");
        d.sample_rate = static_cast<int>(number_of(s, "sample_rate").value_or(0));
        d.bit_rate = number_of(s, "bit_rate");
        if (!d.bit_rate) d.bit_rate = py::to_float(tag_of(s, "BPS"));
        // how long the track is: what it says of itself, and of its file only when it is all there is in it (a
        // film's picture may well end later than its sound)
        d.duration_s = number_of(s, "duration");
        if (!d.duration_s || *d.duration_s <= 0) d.duration_s = clock_of(tag_of(s, "DURATION"));
        if ((!d.duration_s || *d.duration_s <= 0) && alone) d.duration_s = number_of(format, "duration");
        if (d.duration_s && *d.duration_s <= 0) d.duration_s.reset();
        d.bytes = alone ? number_of(format, "size") : py::to_float(tag_of(s, "NUMBER_OF_BYTES"));
        d.track.index = static_cast<int>(number_of(s, "index").value_or(0));
        d.track.codec = d.codec_name;
        d.track.language = tag_of(s, "language");
        d.track.title = tag_of(s, "title");
        d.track.channels = static_cast<int>(number_of(s, "channels").value_or(0));
        d.track.bitrate_kbps = d.bit_rate.value_or(0) / 1000.0;
        d.track.start_s = alone ? 0.0 : number_of(s, "start_time").value_or(0);
        out.push_back(std::move(d));
    }
    return out;
}

struct Closer {
    void operator()(std::FILE *f) const { std::fclose(f); }
};

std::unexpected<Error> stop(std::string text) {
    return fail(Msg::FileUnreadable, std::move(text));
}

} // namespace

std::string Track::label() const {
    std::string text = std::format("#{}", index);
    if (!language.empty()) text += " " + language;
    text += ", " + codec;
    if (channels > 0)
        text += channels == 6   ? " 5.1"
                : channels == 8 ? " 7.1"
                : channels <= 2 ? std::format(" {}.0", channels)
                                : std::format(" {} ch", channels);
    if (bitrate_kbps > 0) text += std::format(", {:.0f} kb/s", bitrate_kbps);
    if (!title.empty()) text += ", \"" + title + "\"";
    return text;
}

std::vector<Track> audio_tracks(const std::string &path, const std::atomic<bool> *cancel) {
    std::vector<Track> tracks;
    for (Described &d : describe_all(path, cancel)) tracks.push_back(std::move(d.track));
    return tracks;
}

rtk::Result<Described> describe(const Source &source, const std::atomic<bool> *cancel) {
    std::vector<Described> all = describe_all(source.path, cancel);
    if (all.empty()) return stop(std::format("{} cannot be read, or has no audio", py::basename(source.path)));
    for (Described &d : all)
        if (source.stream < 0 || d.track.index == source.stream) return std::move(d);
    return stop(std::format("{} has no {}", py::basename(source.path),
                            source.stream < 0 ? std::string("audio track that can be read")
                                              : std::format("audio track #{}", source.stream)));
}

// A decoder's error lines: ffmpeg ends well all the same and leaves the bad frames out, so they have to be counted.
int count_decoder_errors(std::string_view line, bool &last_was_error) {
    static constexpr std::array<std::string_view, 9> patterns = {"error submitting packet",
                                                                 "invalid data found",
                                                                 "invalid frame type",
                                                                 "invalid sample rate",
                                                                 "error while decoding",
                                                                 "header missing",
                                                                 "frame sync error",
                                                                 "corrupt",
                                                                 "invalid nal"};
    const std::string low = py::lower(line);
    static constexpr std::string_view repeated = "last message repeated ";
    if (const std::size_t at = low.find(repeated); at != std::string::npos)
        return last_was_error ? std::atoi(low.c_str() + at + repeated.size()) : 0;
    last_was_error = std::any_of(patterns.begin(), patterns.end(),
                                 [&](std::string_view p) { return low.find(p) != std::string::npos; });
    return last_was_error ? 1 : 0;
}

rtk::Result<Sound> decode(const Source &source, const Described &described, int sample_rate,
                          const std::string &temp_folder, const std::atomic<bool> *cancel) {
    const std::string name = py::basename(source.path);
    const auto channels = static_cast<std::size_t>(described.track.channels);
    if (channels == 0 || described.sample_rate <= 0)
        return stop(std::format("ffprobe could not describe the audio track in {}", name));
    if (auto made = make_folder(temp_folder); !made) return std::unexpected(made.error());
    const std::string raw = py::join(temp_folder, std::format("track_{}.f32", described.track.index)),
                      other = raw + ".resampled";
    const auto tidy = [&] {
        std::remove(raw.c_str());
        std::remove(other.c_str());
    };
    Sound sound;
    const Ran ran = run("ffmpeg",
                        {"-v", "repeat+error", "-nostdin", "-y", "-i", source.path, "-map",
                         std::format("0:{}", described.track.index), "-c:a", "pcm_f32le", "-f", "f32le", raw},
                        cancel);
    if (cancel && cancel->load()) return tidy(), stop("Stopped.");
    if (!ran.ok) return tidy(), stop(std::format("ffmpeg could not decode the audio of {} (is the disk full?)", name));
    sound.decode_errors = ran.errors;
    auto map = MappedFile::open(raw);
    if (!map) return tidy(), std::unexpected(map.error());
    const auto interleaved = [&](const MappedFile &file) {
        const auto *samples = reinterpret_cast<const float *>(file.bytes().data());
        sound.size = file.bytes().size() / (sizeof(float) * channels);
        for (std::size_t c = 0; c < channels; c++) sound.channels.push_back({samples + c, channels, sound.size});
    };
    interleaved(*map);
    if (sound.size == 0) return tidy(), stop(std::format("ffmpeg gave no samples for {}", name));
    if (described.sample_rate != sample_rate) {
        // a channel at a time, each whole in memory once, written one after the other
        std::size_t size = 0;
        {
            std::unique_ptr<std::FILE, Closer> out(std::fopen(other.c_str(), "wb"));
            if (!out) return tidy(), stop(std::format("cannot write {}", other));
            for (const Channel &channel : sound.channels) {
                const std::vector<float> made = resample(channel, described.sample_rate, sample_rate);
                if (cancel && cancel->load()) return tidy(), stop("Stopped.");
                size = made.size();
                if (size == 0 || std::fwrite(made.data(), sizeof(float), size, out.get()) != size)
                    return tidy(),
                           stop(std::format("{} could not be brought to {} Hz (is the disk full?)", name, sample_rate));
            }
        }
        auto resampled = MappedFile::open(other);
        if (!resampled) return tidy(), std::unexpected(resampled.error());
        map = std::move(resampled);
        sound.channels.clear();
        sound.size = size;
        const auto *samples = reinterpret_cast<const float *>(map->bytes().data());
        for (std::size_t c = 0; c < channels; c++) sound.channels.push_back({samples + c * size, 1, size});
    }
    sound.file.emplace(std::move(*map));
    tidy(); // what is mapped stays readable, and its space is given back with the mapping
    sound.sample_rate = sample_rate;
    sound.mono.resize(sound.size);
    for (std::size_t i = 0; i < sound.size; i++) {
        double sum = 0;
        for (const Channel &channel : sound.channels) sum += static_cast<double>(channel[i]);
        sound.mono[i] = static_cast<float>(sum / static_cast<double>(channels));
    }
    return sound;
}

std::vector<Range> damaged_regions(const Source &source, const Described &described, double duration_s,
                                   const std::atomic<bool> *cancel) {
    constexpr int kParts = 10;
    std::vector<Range> regions;
    if (duration_s <= 0) return regions;
    const double part = duration_s / kParts;
    for (int i = 0; i < kParts; i++) {
        const Ran ran = run("ffmpeg",
                            {"-nostdin", "-v", "repeat+error", "-ss", std::format("{:.3f}", i * part), "-t",
                             std::format("{:.3f}", part), "-i", source.path, "-map",
                             std::format("0:{}", described.track.index), "-f", "null", "-"},
                            cancel);
        if (ran.errors == 0) continue;
        if (!regions.empty() && regions.back().second >= i * part - 1e-6)
            regions.back().second = (i + 1) * part;
        else
            regions.emplace_back(i * part, (i + 1) * part);
    }
    return regions;
}

std::optional<int> read_dialnorm(const Source &source, const Described &described, const std::atomic<bool> *cancel) {
    const bool enhanced = described.codec_name == "eac3";
    if (!enhanced && described.codec_name != "ac3") return std::nullopt;
    const Ran ran = run("ffmpeg",
                        {"-nostdin", "-v", "error", "-i", source.path, "-map",
                         std::format("0:{}", described.track.index), "-c", "copy", "-frames:a", "1", "-f", "data", "-"},
                        cancel);
    if (ran.out.size() < 16) return std::nullopt;
    std::size_t at = 0;
    const auto take = [&](int bits) {
        int value = 0;
        for (; bits > 0; bits--, at++)
            value = value * 2 + ((static_cast<unsigned char>(ran.out[at / 8]) >> (7 - at % 8)) & 1);
        return value;
    };
    if (take(16) != 0x0b77) return std::nullopt;
    // the fields in front of it, as ATSC A/52 lists them
    int bsid = 0;
    if (enhanced) {
        at += 2 + 3 + 11 + 2 + 2 + 3 + 1; // stream type, substream, size, rate, blocks, channels, LFE
        bsid = take(5);
        if (bsid < 11 || bsid > 16) return std::nullopt;
    } else {
        at += 16 + 2 + 6; // checksum, rate, size
        bsid = take(5);
        at += 3;
        const int channels = take(3);
        if ((channels & 1) && channels != 1) at += 2; // the centre's level
        if (channels & 4) at += 2;                    // the surrounds' level
        if (channels == 2) at += 2;                   // whether it is matrixed
        at += 1;                                      // LFE
        if (bsid > 10) return std::nullopt;
    }
    const int dialnorm = take(5);
    return dialnorm == 0 ? -31 : -dialnorm; // (0 is reserved, and taken as 31)
}

std::map<std::string, std::size_t> channel_map(const std::string &layout, std::size_t channels) {
    using Names = std::vector<std::string>;
    static const std::map<std::string, Names> layouts = {
        {"mono", {"FC"}},
        {"stereo", {"FL", "FR"}},
        {"2.1", {"FL", "FR", "LFE"}},
        {"3.0", {"FL", "FR", "FC"}},
        {"3.1", {"FL", "FR", "FC", "LFE"}},
        {"4.0", {"FL", "FR", "FC", "BC"}},
        {"4.1", {"FL", "FR", "FC", "LFE", "BC"}},
        {"quad", {"FL", "FR", "BL", "BR"}},
        {"5.0", {"FL", "FR", "FC", "BL", "BR"}},
        {"5.0(side)", {"FL", "FR", "FC", "SL", "SR"}},
        {"5.1", {"FL", "FR", "FC", "LFE", "BL", "BR"}},
        {"5.1(side)", {"FL", "FR", "FC", "LFE", "SL", "SR"}},
        {"6.1", {"FL", "FR", "FC", "LFE", "BC", "SL", "SR"}},
        {"7.1", {"FL", "FR", "FC", "LFE", "BL", "BR", "SL", "SR"}},
    };
    // when the file does not say: what ffmpeg takes that many channels for
    static const std::array<const char *, 9> by_count = {"",    "mono", "stereo", "3.0", "4.0",
                                                         "5.0", "5.1",  "6.1",    "7.1"};
    auto found = layouts.find(py::lower(layout));
    if (found == layouts.end() && channels < by_count.size()) found = layouts.find(by_count[channels]);
    std::map<std::string, std::size_t> map;
    if (found == layouts.end()) return map;
    for (std::size_t i = 0; i < found->second.size() && i < channels; i++) map[found->second[i]] = i;
    return map;
}

std::optional<bool> is_lossless_codec(const std::string &codec_name, const std::string &profile) {
    const std::string codec = py::lower(codec_name), low = py::lower(profile);
    if (codec.empty()) return std::nullopt;
    if (codec.starts_with("pcm_")) return true;
    for (const char *name : {"flac", "alac", "wavpack", "ape", "tta", "truehd", "mlp", "dts_hd_ma"})
        if (codec == name) return true;
    if (codec == "dts" && low.find("hd ma") != std::string::npos) return true;
    for (const char *name : {"aac", "ac3", "eac3", "mp3", "opus", "vorbis", "dts"})
        if (codec == name) return false;
    return std::nullopt;
}

} // namespace rtk::audio_comparison_analysis
