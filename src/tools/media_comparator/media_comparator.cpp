#include "tools/media_comparator/media_comparator.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <set>
#include <utility>

#include <json.hpp>

#include "base/md5.h"
#include "base/process.h"
#include "base/pyos.h"
#include "base/pytext.h"
#include "media/tools.h"

namespace rtk::media_comparator {

namespace {

using nlohmann::json;

constexpr std::array<std::string_view, 4> kMethods = {kStreamCopy, kFullDecode, kStreamhash, kRawInMemory};

// The raw format a codec is written out as (ffmpeg's muxer names).
constexpr std::array<std::pair<std::string_view, std::string_view>, 16> kRawFormats = {{
    {"truehd", "truehd"},
    {"ac3", "ac3"},
    {"dts", "dts"},
    {"aac", "adts"},
    {"flac", "flac"},
    {"opus", "opus"},
    {"vorbis", "ogg"},
    {"h264", "h264"},
    {"hevc", "hevc"},
    {"mpeg2video", "mpeg2video"},
    {"subrip", "srt"},
    {"ass", "ass"},
    {"dvd_subtitle", "vobsub"},
    {"pcm_s16le", "s16le"},
    {"pcm_s24le", "s24le"},
    {"pcm_s32le", "s32le"},
}};

std::unexpected<Error> say(std::string text) {
    return fail(Msg::None, std::move(text));
}

struct Ran {
    ExitStatus status;
    std::string out, err;
};
// Runs our ffmpeg or ffprobe and keeps what it printed. on_bytes: standard
// output is handed over as it comes instead of kept.
Result<Ran> run(std::string_view program, std::vector<std::string> args, const std::atomic<bool> *cancel,
                const std::function<void(std::string_view)> &on_bytes = {}) {
    auto path = media::our_program(program);
    if (!path) return std::unexpected(path.error());
    args.insert(args.begin(), *path);
    Ran ran;
    ProcessOptions options;
    options.on_stdout_bytes = on_bytes ? on_bytes : [&ran](std::string_view bytes) { ran.out += bytes; };
    options.on_stderr_line = [&ran](std::string_view line) { ran.err += std::string(line) + "\n"; };
    options.cancel = cancel;
    const auto status = run_process(args, options);
    if (!status) return std::unexpected(status.error());
    ran.status = *status;
    return ran;
}

std::string map_arg(std::int64_t index) {
    return std::format("0:{}", index);
}

std::string upper(std::string_view text) {
    return py::upper_ascii(text);
}
std::string shown(const std::string &value) {
    return value.empty() ? "N/A" : value;
}

// The first number after `label` and whitespace on the line: [-+]?\d+(?:\.\d+)?
std::optional<std::pair<double, std::size_t>> number_after(std::string_view line, std::string_view label,
                                                           std::size_t from = 0) {
    for (std::size_t at = line.find(label, from); at != std::string_view::npos; at = line.find(label, at + 1)) {
        std::size_t i = at + label.size();
        const std::size_t spaces = i;
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) i++;
        if (i == spaces) continue;
        std::size_t j = i;
        if (j < line.size() && (line[j] == '-' || line[j] == '+')) j++;
        const std::size_t digits = j;
        while (j < line.size() && line[j] >= '0' && line[j] <= '9') j++;
        if (j == digits) continue;
        if (j + 1 < line.size() && line[j] == '.' && line[j + 1] >= '0' && line[j + 1] <= '9') {
            j++;
            while (j < line.size() && line[j] >= '0' && line[j] <= '9') j++;
        }
        if (const auto value = py::to_float(line.substr(i, j - i))) return std::pair(*value, j);
    }
    return std::nullopt;
}

} // namespace

std::span<const std::string_view> methods() {
    return kMethods;
}

Result<void> check_programs() {
    for (const std::string_view program : {"ffmpeg", "ffprobe"})
        if (auto path = media::our_program(program); !path)
            return say(std::format("FATAL ERROR: {}.", path.error().text));
    return {};
}

Result<std::vector<Stream>> get_stream_info(const std::string &path, const std::atomic<bool> *cancel) {
    if (!py::getsize(path)) return say(std::format("Error: File not found at '{}'", path));
    const auto ran = run("ffprobe", {"-v", "quiet", "-print_format", "json", "-show_streams", path}, cancel);
    if (!ran) return say(std::format("ffprobe error: {}", ran.error().text));
    if (!ran->status.ok()) return say(std::format("ffprobe error: {}", ran->err));
    json data;
    try {
        data = json::parse(ran->out);
    } catch (const json::exception &) {
        return say("Error: Failed to parse ffprobe JSON output.");
    }
    std::vector<Stream> streams;
    const auto found = data.is_object() ? data.find("streams") : data.end();
    if (!data.is_object() || found == data.end() || !found->is_array()) return streams;
    for (const json &s : *found) {
        if (!s.is_object()) continue;
        Stream stream;
        if (const auto i = s.find("index"); i != s.end() && i->is_number_integer())
            stream.index = i->get<std::int64_t>();
        if (const auto t = s.find("codec_type"); t != s.end() && t->is_string())
            stream.codec_type = t->get<std::string>();
        if (const auto n = s.find("codec_name"); n != s.end() && n->is_string())
            stream.codec_name = n->get<std::string>();
        streams.push_back(std::move(stream));
    }
    return streams;
}

Result<std::string> hash_stream(std::string_view method, const std::string &path, std::int64_t index,
                                std::string_view codec_name, const std::atomic<bool> *cancel) {
    if (method == kRawInMemory) {
        std::string_view format;
        for (const auto &[codec, raw] : kRawFormats)
            if (codec == codec_name) format = raw;
        if (format.empty()) return say(std::format("Unsupported codec '{}' for raw extraction.", codec_name));
        Md5 md5;
        const auto ran = run(
            "ffmpeg", {"-v", "error", "-i", path, "-map", map_arg(index), "-c", "copy", "-f", std::string(format), "-"},
            cancel, [&md5](std::string_view bytes) { md5.update(bytes.data(), bytes.size()); });
        if (!ran) return say(std::format("An error occurred during in-memory hashing: {}", ran.error().text));
        if (!ran->status.ok()) return say(std::format("ffmpeg error during raw extraction: {}", ran->err));
        return md5.hex();
    }
    std::vector<std::string> args = {"-v", "error", "-i", path, "-map", map_arg(index)};
    if (method == kStreamCopy) args.insert(args.end(), {"-c", "copy"});
    args.insert(args.end(), {"-f", method == kStreamhash ? "streamhash" : "hash", "-hash", "MD5", "-"});
    const auto ran = run("ffmpeg", args, cancel);
    if (!ran) return say(std::format("ffmpeg error: {}", ran.error().text));
    if (!ran->status.ok()) return say(std::format("ffmpeg error: {}", ran->err));
    const std::string line = py::strip(ran->out);
    if (method == kStreamhash) {
        if (const std::size_t at = line.find("MD5="); at != std::string::npos) return line.substr(line.rfind('=') + 1);
        return say(std::format("Error: Could not parse streamhash output. Got: {}", line));
    }
    if (line.starts_with("MD5=")) {
        const std::string rest = line.substr(4);
        return rest.substr(0, rest.find('=')); // .split("=")[1]
    }
    return say("Error: Could not find MD5 hash in ffmpeg output.");
}

std::optional<std::vector<std::string>>
run_comparison(const CompareParams &params, const std::function<void(int)> &progress, const std::atomic<bool> *cancel) {
    const auto stopped = [&] { return cancel && cancel->load(); };
    const auto all1 = get_stream_info(params.file1, cancel);
    if (!all1) return std::vector<std::string>{all1.error().text};
    const auto all2 = get_stream_info(params.file2, cancel);
    if (!all2) return std::vector<std::string>{all2.error().text};

    std::vector<std::string> report;
    const auto wanted = [&](const std::vector<Stream> &all) {
        std::vector<Stream> out;
        for (const Stream &s : all)
            if (params.stream_type.empty() || s.codec_type == params.stream_type) out.push_back(s);
        return out;
    };
    const std::vector<Stream> streams1 = wanted(*all1), streams2 = wanted(*all2);
    report.push_back(params.stream_type.empty()
                         ? std::string("Comparing all streams.")
                         : std::format("Comparing all individual '{}' streams.", params.stream_type));
    report.push_back(
        std::format("File 1: {} ({} matching streams found)", py::basename(params.file1), streams1.size()));
    report.push_back(
        std::format("File 2: {} ({} matching streams found)", py::basename(params.file2), streams2.size()));
    report.push_back(std::format("Method: {}", params.method));
    report.emplace_back(std::string(60, '-'));
    if (streams1.empty() || streams2.empty()) {
        report.emplace_back("No streams of the specified type found in one or both files.");
        return report;
    }

    const std::size_t total = streams1.size() + streams2.size();
    std::size_t processed = 0;
    const auto step = [&] {
        processed++;
        if (progress) progress(static_cast<int>(100 * processed / total));
    };

    struct Other {
        std::int64_t index;
        std::string hash, type, codec; // hash: or "Error: ..." when it could not be made
        bool matched = false;
    };
    std::vector<Other> details2;
    for (const Stream &s : streams2) {
        if (stopped()) return std::nullopt;
        step();
        const auto hash = hash_stream(params.method, params.file2, s.index, shown(s.codec_name), cancel);
        if (stopped()) return std::nullopt;
        // one index, one entry: a later stream of the same index takes the earlier one's place
        const Other entry{s.index, hash ? *hash : std::format("Error: {}", hash.error().text), shown(s.codec_type),
                          shown(s.codec_name)};
        const auto same =
            std::find_if(details2.begin(), details2.end(), [&](const Other &o) { return o.index == s.index; });
        if (same != details2.end())
            *same = entry;
        else
            details2.push_back(entry);
    }

    std::set<std::int64_t> matched1;
    report.emplace_back("--- Detailed Comparison ---");
    for (const Stream &s : streams1) {
        if (stopped()) return std::nullopt;
        step();
        report.push_back(
            std::format("\n[File 1] Stream #{} ({}, {})", s.index, upper(shown(s.codec_type)), shown(s.codec_name)));
        const auto hash = hash_stream(params.method, params.file1, s.index, shown(s.codec_name), cancel);
        if (stopped()) return std::nullopt;
        if (!hash) {
            report.push_back(std::format("  - HASH ERROR: {}", hash.error().text));
            continue;
        }
        report.push_back(std::format("  - Hash (MD5): {}", *hash));
        bool found = false;
        for (Other &other : details2)
            if (*hash == other.hash) {
                report.push_back(std::format("  - MATCH: Identical to File 2, Stream #{} ({}, {})", other.index,
                                             upper(other.type), other.codec));
                found = other.matched = true;
                matched1.insert(s.index);
                break;
            }
        if (!found) report.emplace_back("  - NO MATCH found in File 2.");
    }

    report.push_back("\n" + std::string(60, '-'));
    report.emplace_back("--- Summary of Unmatched Streams ---");
    const std::string what = params.stream_type.empty() ? "streams" : params.stream_type;
    if (std::all_of(streams1.begin(), streams1.end(), [&](const Stream &s) { return matched1.contains(s.index); })) {
        report.push_back(std::format("[File 1] All '{}' streams matched.", what));
    } else {
        for (const Stream &s : streams1)
            if (!matched1.contains(s.index))
                report.push_back(std::format("[File 1] Unmatched: Stream #{} ({}, {})", s.index,
                                             upper(shown(s.codec_type)), shown(s.codec_name)));
    }
    report.emplace_back("");
    if (std::all_of(details2.begin(), details2.end(), [](const Other &o) { return o.matched; })) {
        report.push_back(std::format("[File 2] All '{}' streams were matched.", what));
    } else {
        for (const Other &other : details2)
            if (!other.matched)
                report.push_back(std::format("[File 2] Unmatched: Stream #{} ({}, {})", other.index, upper(other.type),
                                             other.codec));
    }
    return report;
}

int measure_leading_silence_ms(const std::string &path, std::int64_t index, int window_ms, int noise_db, int min_gap_ms,
                               const std::atomic<bool> *cancel) {
    const double ws = std::max(0.05, window_ms / 1000.0), mg = std::max(0.0, min_gap_ms / 1000.0);
    const auto ran =
        run("ffmpeg",
            {"-hide_banner", "-nostats", "-v", "info", "-t", py::repr_float(ws), "-i", path, "-map", map_arg(index),
             "-af", std::format("silencedetect=noise={}dB:d={}", noise_db, py::repr_float(mg)), "-f", "null", "-"},
            cancel);
    if (!ran) return 0;
    bool started = false;
    double start = 0, duration = 0;
    std::size_t at = 0;
    while (at <= ran->err.size()) {
        std::size_t end = ran->err.find('\n', at);
        if (end == std::string::npos) end = ran->err.size();
        const std::string_view line = std::string_view(ran->err).substr(at, end - at);
        at = end + 1;
        if (const auto s = number_after(line, "silence_start:"))
            if (!started && std::fabs(s->first - 0.0) <= 0.02) {
                started = true;
                start = s->first;
            }
        // silence_end:\s+(n)\s+\|\s+silence_duration:\s+(n)
        if (const auto e = number_after(line, "silence_end:"); e && started) {
            std::size_t i = e->second;
            const std::size_t before = i;
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) i++;
            if (i == before || i >= line.size() || line[i] != '|') continue;
            const std::size_t bar = ++i;
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) i++;
            if (i == bar || !line.substr(i).starts_with("silence_duration:")) continue;
            const auto d = number_after(line.substr(i), "silence_duration:");
            if (!d || line.substr(i).find("silence_duration:") != 0) continue;
            if (std::fabs((start + d->first) - e->first) < 0.05) {
                duration = std::max(duration, d->first);
                break;
            }
        }
    }
    if (started && duration == 0.0) duration = ws; // silent to the window's end
    return static_cast<int>(py::round_half_even(duration * 1000.0));
}

Result<std::string> hash_decoded_with_filters(const std::string &path, std::int64_t index, double trim_start_sec,
                                              std::optional<int> sample_rate, std::optional<int> channels,
                                              const std::atomic<bool> *cancel) {
    std::string filter = trim_start_sec > 0
                             ? std::format("atrim=start={},asetpts=PTS-STARTPTS", py::repr_float(trim_start_sec))
                             : std::string("asetpts=PTS-STARTPTS");
    if (sample_rate && *sample_rate != 0) filter += std::format(",aresample={}", *sample_rate);
    std::vector<std::string> args = {"-v", "error", "-i", path, "-map", map_arg(index), "-af", filter};
    if (channels && *channels > 0) args.insert(args.end(), {"-ac", std::to_string(*channels)});
    args.insert(args.end(), {"-f", "hash", "-hash", "MD5", "-"});
    const auto ran = run("ffmpeg", args, cancel);
    if (!ran) return say(ran.error().text);
    if (!ran->status.ok()) return say(ran->err.empty() ? "ffmpeg error" : ran->err);
    const std::string line = py::strip(ran->out);
    if (line.starts_with("MD5=")) return line.substr(4);
    return say(std::format("Unexpected hash output: {}", line));
}

std::optional<std::vector<std::string>> run_aligned_audio(const AlignParams &params, const std::atomic<bool> *cancel) {
    const auto stopped = [&] { return cancel && cancel->load(); };
    const auto all1 = get_stream_info(params.file1, cancel);
    const auto all2 = get_stream_info(params.file2, cancel);
    if (!all1) return std::vector<std::string>{all1.error().text};
    if (!all2) return std::vector<std::string>{all2.error().text};
    const auto audio = [](const std::vector<Stream> &all) {
        std::vector<Stream> out;
        for (const Stream &s : all)
            if (s.codec_type == "audio") out.push_back(s);
        return out;
    };
    const std::vector<Stream> a1 = audio(*all1), a2 = audio(*all2);

    std::vector<std::string> report = {
        "Comparing all individual 'audio' streams with decode→align→hash.",
        std::format("File 1: {} ({} audio streams)", py::basename(params.file1), a1.size()),
        std::format("File 2: {} ({} audio streams)", py::basename(params.file2), a2.size()),
        "Method: Aligned Full Decode (Audio)",
        std::string(60, '-'),
    };
    if (a1.empty() || a2.empty()) {
        report.emplace_back("No audio streams in one or both files.");
        return report;
    }

    // the stream asked for, or the file's first audio stream when it has none of that index
    const auto pick = [](const std::vector<Stream> &streams, int asked) {
        for (const Stream &s : streams)
            if (s.index == asked) return s.index;
        return streams.front().index;
    };
    const std::int64_t idx1 = pick(a1, params.idx1), idx2 = pick(a2, params.idx2);
    double offset_sec = std::max(0.0, params.offset_ms / 1000.0);
    bool trim_file1 = params.trim_file1;
    if (params.auto_detect) {
        const int l1 = measure_leading_silence_ms(params.file1, idx1, params.window_ms, params.noise_db,
                                                  params.min_gap_ms, cancel);
        const int l2 = measure_leading_silence_ms(params.file2, idx2, params.window_ms, params.noise_db,
                                                  params.min_gap_ms, cancel);
        if (stopped()) return std::nullopt;
        report.push_back(
            std::format("Auto-detect: leading silence  F1(idx {})={} ms,  F2(idx {})={} ms", idx1, l1, idx2, l2));
        if (std::abs(l1 - l2) >= 100) {
            trim_file1 = l1 > l2;
            offset_sec = std::abs(l1 - l2) / 1000.0;
            report.push_back(std::format("Auto chose: trim {:.3f}s from File {}.", offset_sec, trim_file1 ? 1 : 2));
        } else {
            report.emplace_back("Auto-detect: inconclusive (<100 ms). Using manual offset setting if provided.");
        }
    }
    const std::optional<int> sr = params.sample_rate && *params.sample_rate > 0 ? params.sample_rate : std::nullopt;
    const std::optional<int> ch = params.channels && *params.channels > 0 ? params.channels : std::nullopt;
    report.push_back(std::format("Alignment plan: trim {:.3f}s from {}; normalize sr={}, ch={}", offset_sec,
                                 trim_file1 ? "File 1" : "File 2", sr ? std::to_string(*sr) : "keep",
                                 ch ? std::to_string(*ch) : "keep"));
    report.emplace_back("--- Detailed Comparison ---");

    struct Other {
        std::int64_t index;
        std::string hash, codec;
        bool matched = false;
    };
    std::vector<Other> details2;
    for (const Stream &s : a2) {
        if (stopped()) return std::nullopt;
        const auto hash =
            hash_decoded_with_filters(params.file2, s.index, trim_file1 ? 0.0 : offset_sec, sr, ch, cancel);
        const Other entry{s.index, hash ? *hash : std::format("Error: {}", hash.error().text), shown(s.codec_name)};
        const auto same =
            std::find_if(details2.begin(), details2.end(), [&](const Other &o) { return o.index == s.index; });
        if (same != details2.end())
            *same = entry;
        else
            details2.push_back(entry);
    }
    std::set<std::int64_t> matched1;
    for (const Stream &s : a1) {
        if (stopped()) return std::nullopt;
        report.push_back(std::format("\n[File 1] Audio stream #{} ({})", s.index, shown(s.codec_name)));
        const auto hash =
            hash_decoded_with_filters(params.file1, s.index, trim_file1 ? offset_sec : 0.0, sr, ch, cancel);
        if (stopped()) return std::nullopt;
        if (!hash) {
            report.push_back(std::format("  - HASH ERROR: {}", hash.error().text));
            continue;
        }
        report.push_back(std::format("  - Hash (MD5): {}", *hash));
        bool found = false;
        for (Other &other : details2)
            if (*hash == other.hash) {
                report.push_back(std::format("  - MATCH: File 2 stream #{} ({})", other.index, other.codec));
                found = other.matched = true;
                matched1.insert(s.index);
                break;
            }
        if (!found) report.emplace_back("  - NO MATCH found in File 2.");
    }

    report.push_back("\n" + std::string(60, '-'));
    report.emplace_back("--- Summary of Unmatched Streams ---");
    if (std::all_of(a1.begin(), a1.end(), [&](const Stream &s) { return matched1.contains(s.index); })) {
        report.emplace_back("[File 1] All audio streams matched after alignment.");
    } else {
        for (const Stream &s : a1)
            if (!matched1.contains(s.index))
                report.push_back(std::format("[File 1] Unmatched: Stream #{} ({})", s.index, shown(s.codec_name)));
    }
    if (std::all_of(details2.begin(), details2.end(), [](const Other &o) { return o.matched; })) {
        report.emplace_back("[File 2] All audio streams were matched by a stream in File 1.");
    } else {
        for (const Other &other : details2)
            if (!other.matched)
                report.push_back(
                    std::format("[File 2] Unmatched: Stream #{} ({})  MD5={}", other.index, other.codec, other.hash));
    }
    return report;
}

} // namespace rtk::media_comparator
