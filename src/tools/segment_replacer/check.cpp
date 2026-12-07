// What is read of the two files and everything that is checked before a
// replacement is made (segment_replacer.h).

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <map>
#include <optional>

#include <json.hpp>

#include "base/process.h"
#include "base/pyos.h"
#include "base/pytext.h"
#include "base/xml.h"
#include "media/tools.h"
#include "tools/segment_replacer/internal.h"

namespace rtk::segment_replacer {

using nlohmann::json;

Captured run_capture(const std::vector<std::string> &argv, const std::atomic<bool> *cancel,
                     const std::function<void(std::string_view)> &on_bytes) {
    Captured c;
    ProcessOptions options;
    options.on_stdout_bytes = on_bytes ? on_bytes : [&c](std::string_view bytes) { c.out += bytes; };
    options.on_stderr_line = [&c](std::string_view line) { c.err += std::string(line) + "\n"; };
    options.cancel = cancel;
    const auto status = run_process(argv, options);
    c.started = status.has_value();
    c.ok = status && status->ok();
    return c;
}

std::string ours(std::string_view program) {
    const auto path = media::our_program(program);
    return path ? *path : std::string(program);
}

namespace {

std::unexpected<Error> stop(std::string text) {
    return fail(Msg::None, std::move(text));
}

// "HH:MM:SS.nnnnnnnnn" in ns; -1 when it is not that
std::int64_t chapter_ns(std::string_view text) {
    long long h = 0, m = 0, s = 0;
    char frac[16] = {0};
    const std::string copy(text);
    if (std::sscanf(copy.c_str(), "%lld:%lld:%lld.%9[0-9]", &h, &m, &s, frac) < 3) return -1;
    std::string ns(frac);
    ns.resize(9, '0');
    return ((h * 60 + m) * 60 + s) * 1000000000LL + std::atoll(ns.c_str());
}

} // namespace

Result<FileInfo> probe(const std::string &path, const std::atomic<bool> *cancel) {
    FileInfo info;
    info.path = path;
    if (!py::isfile(path)) return stop(std::format("{} is not a file", path));

    const Captured merged = run_capture({"mkvmerge", "-J", path}, cancel);
    if (!merged.started) return stop("mkvmerge is not installed (MKVToolNix)");
    const json data = json::parse(merged.out, nullptr, false);
    if (!data.is_object() || !data.contains("tracks"))
        return stop(std::format("mkvmerge cannot read {}", py::basename(path)));
    if (data.contains("errors") && !data["errors"].empty())
        return stop(
            std::format("mkvmerge cannot read {}: {}", py::basename(path), data["errors"][0].get<std::string>()));
    if (data.value("container", json::object()).value("type", std::string()) != "Matroska")
        return stop(std::format("{} is not a Matroska file", py::basename(path)));
    info.title =
        data.value("container", json::object()).value("properties", json::object()).value("title", std::string());
    for (const json &a : data.value("attachments", json::array()))
        info.attachments.push_back({a.value("id", std::int64_t{0}), a.value("size", std::int64_t{0}),
                                    a.value("file_name", std::string()), a.value("content_type", std::string()),
                                    a.value("description", std::string())});
    info.has_tags =
        !data.value("global_tags", json::array()).empty() || !data.value("track_tags", json::array()).empty();
    for (const json &t : data["tracks"]) {
        const json props = t.value("properties", json::object());
        {
            TrackInfo track;
            track.id = t.value("id", std::int64_t{0});
            track.type = t.value("type", std::string());
            track.codec_id = props.value("codec_id", std::string());
            track.language = props.value("language", std::string("und"));
            track.language_ietf = props.value("language_ietf", std::string());
            track.name = props.value("track_name", std::string());
            track.is_default = props.value("default_track", true);
            track.forced = props.value("forced_track", false);
            track.enabled = props.value("enabled_track", true);
            track.hearing_impaired = props.value("flag_hearing_impaired", false);
            track.visual_impaired = props.value("flag_visual_impaired", false);
            track.original = props.value("flag_original", false);
            track.commentary = props.value("flag_commentary", false);
            track.text_descriptions = props.value("flag_text_descriptions", false);
            track.zlib = props.value("content_encoding_algorithms", std::string()).find('0') != std::string::npos;
            track.start_ns = props.value("minimum_timestamp", std::int64_t{0});
            track.shape =
                track.type == "audio"
                    ? std::format("{} channel(s), {} Hz, {} bits", props.value("audio_channels", 0),
                                  props.value("audio_sampling_frequency", 0), props.value("audio_bits_per_sample", 0))
                    : props.value("pixel_dimensions", std::string());
            json stated = json::object();
            for (const auto &[key, value] : props.items()) {
                if (key == "uid" || key == "number" || key.starts_with("tag_") || key == "num_index_entries") continue;
                if (track.type == "video" && key.starts_with("codec_private")) continue;
                stated[key] = value;
            }
            track.properties = stated.dump();
            info.tracks.push_back(std::move(track));
        }
        if (t.value("type", std::string()) == "video" && info.video_track < 0) {
            info.video_track = t.value("id", std::int64_t{0});
            info.codec = t.value("codec", std::string());
            info.codec_id = props.value("codec_id", std::string());
            info.frame_duration_ns = props.value("default_duration", std::int64_t{0});
            info.language = props.value("language", std::string("und"));
            info.track_name = props.value("track_name", std::string());
            const std::string size = props.value("pixel_dimensions", std::string());
            if (const std::size_t x = size.find('x'); x != std::string::npos) {
                info.width = std::atoi(size.substr(0, x).c_str());
                info.height = std::atoi(size.substr(x + 1).c_str());
            }
        } else {
            info.other_tracks.push_back(t.value("id", std::int64_t{0}));
        }
    }
    if (info.video_track < 0) return stop(std::format("{} has no video track", py::basename(path)));

    // the chapters, from mkvextract's standard output (nothing is written)
    if (const Captured chapters = run_capture({"mkvextract", path, "chapters"}, cancel);
        chapters.ok && !py::is_blank(chapters.out))
        if (const auto root = parse_xml(chapters.out)) {
            for (const bool spaced : {true, false}) {
                const std::string prefix = spaced ? "{urn:matroskachapters}" : "";
                for (const XmlElement *atom : root->iter(prefix + "ChapterAtom")) {
                    const XmlElement *start = atom->find(prefix + "ChapterTimeStart");
                    if (!start) continue;
                    const std::int64_t ns = chapter_ns(start->text);
                    if (ns < 0) continue;
                    std::string name;
                    if (const XmlElement *display = atom->find(prefix + "ChapterDisplay"))
                        if (const XmlElement *text = display->find(prefix + "ChapterString")) name = text->text;
                    info.chapters.push_back({ns, name});
                }
                if (!info.chapters.empty()) break;
            }
        }
    std::sort(info.chapters.begin(), info.chapters.end(),
              [](const Chapter &a, const Chapter &b) { return a.start_ns < b.start_ns; });

    const Captured stream = run_capture({ours("ffprobe"), "-v", "error", "-select_streams", "v:0", "-show_entries",
                                         "stream=profile,level,pix_fmt,field_order", "-of", "json", path},
                                        cancel);
    if (const json described = json::parse(stream.out, nullptr, false);
        described.is_object() && described.contains("streams") && !described["streams"].empty()) {
        const json &s = described["streams"][0];
        info.profile = s.value("profile", std::string());
        info.pix_fmt = s.value("pix_fmt", std::string());
        info.field_order = s.value("field_order", std::string());
        info.level = s.value("level", 0);
    }

    // every video frame as it is stored: when it is shown, and whether it is a key frame
    const Captured packets = run_capture({ours("ffprobe"), "-v", "error", "-select_streams", "v:0", "-show_entries",
                                          "packet=pts_time,flags", "-of", "csv=p=0", path},
                                         cancel);
    if (!packets.ok) return stop(std::format("ffprobe cannot list the video frames of {}", py::basename(path)));
    std::vector<std::pair<std::int64_t, bool>> stored;
    std::size_t at = 0;
    while (at < packets.out.size()) {
        std::size_t end = packets.out.find('\n', at);
        if (end == std::string::npos) end = packets.out.size();
        const std::string_view line = std::string_view(packets.out).substr(at, end - at);
        at = end + 1;
        const std::size_t comma = line.find(',');
        if (comma == std::string_view::npos) continue;
        const auto seconds = py::to_float(line.substr(0, comma));
        if (!seconds) continue;
        stored.emplace_back(py::round_half_even(*seconds * 1000.0),
                            line.substr(comma + 1).find('K') != std::string_view::npos);
    }
    if (stored.empty()) return stop(std::format("{} has no video frames", py::basename(path)));
    for (const auto &frame : stored) info.stored_ms.push_back(frame.first);
    std::stable_sort(stored.begin(), stored.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    for (const auto &frame : stored) {
        info.shown_ms.push_back(frame.first);
        info.shown_key.push_back(frame.second);
    }
    // A track that does not state how long a frame lasts: worked out of the
    // frames' own times (whole ms, so right to within a ms over the file).
    if (info.frame_duration_ns <= 0 && info.shown_ms.size() > 1) {
        info.duration_stated = false;
        info.frame_duration_ns =
            static_cast<std::int64_t>(std::llround(static_cast<double>(info.shown_ms.back() - info.shown_ms.front()) *
                                                   1e6 / static_cast<double>(info.shown_ms.size() - 1)));
    }
    return info;
}

std::string frame_time(const FileInfo &file, int frame) {
    const auto total = static_cast<int>(file.shown_ms.size());
    std::int64_t ms = 0;
    if (frame >= 0 && frame < total)
        ms = file.shown_ms[static_cast<std::size_t>(frame)];
    else if (total > 0)
        ms = file.shown_ms.back() + file.frame_duration_ns / 1000000; // one past the last frame
    return std::format("{}:{:02d}:{:02d}.{:03d}", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
}

namespace {

// The frame shown at that time; -1 when no frame starts within half a frame of it.
int frame_at(const FileInfo &file, std::int64_t ns) {
    const double ms = static_cast<double>(ns) / 1e6;
    const auto after =
        std::lower_bound(file.shown_ms.begin(), file.shown_ms.end(), static_cast<std::int64_t>(std::floor(ms)));
    int best = -1;
    double nearest = static_cast<double>(file.frame_duration_ns) / 2e6;
    for (auto it = after == file.shown_ms.begin() ? after : after - 1; it != file.shown_ms.end() && it <= after + 1;
         ++it) {
        const double away = std::fabs(static_cast<double>(*it) - ms);
        if (away <= nearest) {
            nearest = away;
            best = static_cast<int>(it - file.shown_ms.begin());
        }
    }
    return best;
}

// A cut in front of that frame leaves both sides whole: the frame is a key
// frame, and no frame stored on one side of it is shown on the other.
std::string cut_problem(const FileInfo &file, int frame) {
    const auto total = static_cast<int>(file.shown_ms.size());
    if (frame <= 0 || frame >= total) return {};
    if (!file.shown_key[static_cast<std::size_t>(frame)]) return "it is not a key frame";
    const std::int64_t ms = file.shown_ms[static_cast<std::size_t>(frame)];
    const auto stored = std::find(file.stored_ms.begin(), file.stored_ms.end(), ms);
    for (auto it = file.stored_ms.begin(); it != stored; ++it)
        if (*it > ms) return "a frame stored before it is shown after it";
    for (auto it = stored + 1; it != file.stored_ms.end(); ++it)
        if (*it < ms) return "a frame stored after it is shown before it (the group of pictures is open)";
    return {};
}

// ---- pictures: small grey frames, and how alike two are ----

constexpr int kSmallWidth = 192, kSmallHeight = 108;
constexpr std::size_t kSmallPixels = static_cast<std::size_t>(kSmallWidth) * kSmallHeight;

struct Frames {
    int first = 0, count = 0; // the frames held: [first, first + count)
    std::vector<std::uint8_t> pixels;
    const std::uint8_t *at(int frame) const {
        return pixels.data() + static_cast<std::size_t>(frame - first) * kSmallPixels;
    }
    bool has(int frame) const { return frame >= first && frame < first + count; }
};

// The time to seek to so that decoding starts on that frame: half a frame before it.
std::string seek_seconds(const FileInfo &file, int frame) {
    const double ms = static_cast<double>(file.shown_ms[static_cast<std::size_t>(frame)]) -
                      static_cast<double>(file.frame_duration_ns) / 2e6;
    return std::format("{:.6f}", std::max(ms, 0.0) / 1000.0);
}

Frames small_frames(const FileInfo &file, int first, int count, const std::atomic<bool> *cancel) {
    Frames frames;
    frames.first = first;
    std::vector<std::string> args = {ours("ffmpeg"), "-nostdin", "-v", "error"};
    if (first > 0) args.insert(args.end(), {"-ss", seek_seconds(file, first)});
    args.insert(args.end(), {"-i", file.path, "-map", "0:v:0", "-frames:v", std::to_string(count), "-vf",
                             std::format("scale={}:{}:flags=area,format=gray", kSmallWidth, kSmallHeight), "-fps_mode",
                             "passthrough", "-f", "rawvideo", "-"});
    frames.pixels.reserve(static_cast<std::size_t>(count) * kSmallPixels);
    run_capture(args, cancel,
                [&](std::string_view bytes) { frames.pixels.insert(frames.pixels.end(), bytes.begin(), bytes.end()); });
    frames.count = static_cast<int>(frames.pixels.size() / kSmallPixels);
    return frames;
}

// How far apart two pictures are: the mean difference of their pixels (0: the same picture).
double distance(const std::uint8_t *a, const std::uint8_t *b) {
    std::uint64_t sum = 0;
    for (std::size_t i = 0; i < kSmallPixels; i++)
        sum += static_cast<std::uint64_t>(std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])));
    return static_cast<double>(sum) / static_cast<double>(kSmallPixels);
}

double likeness_db(const std::uint8_t *a, const std::uint8_t *b) {
    double squares = 0;
    for (std::size_t i = 0; i < kSmallPixels; i++) {
        const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
        squares += d * d;
    }
    if (squares == 0) return 99.0;
    return std::min(99.0, 10.0 * std::log10(255.0 * 255.0 / (squares / static_cast<double>(kSmallPixels))));
}

} // namespace

std::optional<std::string> extension_for(const TrackInfo &track) {
    const std::string cid = py::upper_ascii(track.codec_id);
    const auto has = [&](const char *part) { return cid.find(part) != std::string::npos; };
    if (track.type == "video") {
        if (has("V_MPEGH/ISO/HEVC")) return "h265";
        if (has("V_MPEG4/ISO/AVC")) return "h264";
        if (has("V_MPEG1") || has("V_MPEG2")) return "mpg";
        if (has("V_VP9") || has("V_VP8") || has("V_AV1")) return "ivf";
        return std::nullopt;
    }
    if (track.type == "audio") {
        if (has("A_MS/ACM")) return std::nullopt;
        if (has("A_TRUEHD")) return "thd";
        if (has("A_EAC3")) return "eac3";
        if (has("A_AC3")) return "ac3";
        if (has("A_DTS")) return "dts";
        if (has("A_AAC")) return "aac";
        if (has("A_FLAC")) return "flac";
        if (has("A_OPUS")) return "opus";
        if (has("A_VORBIS")) return "ogg";
        if (has("A_PCM")) return "wav";
        if (has("A_MPEG")) return "mp3";
        return std::nullopt;
    }
    if (track.type == "subtitles") {
        if (has("S_TEXT/ASS")) return "ass";
        if (has("S_TEXT/SSA")) return "ssa";
        if (has("S_TEXT/UTF8")) return "srt";
        if (has("S_HDMV/PGS")) return "sup";
        if (has("S_VOBSUB")) return "sub";
        return std::nullopt;
    }
    return std::nullopt;
}

namespace {

bool is_black(const std::uint8_t *a) {
    double sum = 0, squares = 0;
    for (std::size_t i = 0; i < kSmallPixels; i++) {
        sum += a[i];
        squares += static_cast<double>(a[i]) * a[i];
    }
    const double mean = sum / static_cast<double>(kSmallPixels);
    return mean < 24.0 && squares / static_cast<double>(kSmallPixels) - mean * mean < 9.0;
}

// Black but for a little of it: text over black (credits), as against a
// picture. Most of the frame is as dark as a black frame.
bool is_mostly_black(const std::uint8_t *a) {
    std::size_t dark = 0;
    for (std::size_t i = 0; i < kSmallPixels; i++) dark += a[i] < 32;
    return dark * 10 >= kSmallPixels * 8;
}

// Where the replacement's frames sit on the main file's timeline: how many
// frames further on in the replacement a frame of the chapter is than the two
// first frames say (24: the replacement opens with a second the chapter does
// not have). Frames of the chapter, spread over all of it, are laid over the
// replacement at every shift; the shift at which they are most alike is it.
// Black frames say nothing and are passed over. What is found is only a
// proposal: the checks after it judge every frame at that place.
int find_shift(const Frames &main, int S, int piece, const Frames &repl, int R0, int R1) {
    constexpr int kFurthest = 500, kSamples = 400;
    constexpr std::size_t kStep = 7; // every seventh pixel is enough to tell
    constexpr double kUnlike = 30.0; // no pair counts for more than this: credits must not outweigh the picture
    std::vector<int> samples;
    for (int k = 0; k < piece; k++)
        if (!is_black(main.at(S + k))) samples.push_back(k);
    if (samples.empty()) return 0;
    if (const auto n = static_cast<int>(samples.size()); n > kSamples) {
        std::vector<int> fewer;
        for (int i = 0; i < kSamples; i++)
            fewer.push_back(samples[static_cast<std::size_t>(static_cast<std::int64_t>(i) * n / kSamples)]);
        samples = std::move(fewer);
    }
    const auto unlike = [&](int shift) {
        double sum = 0;
        for (const int k : samples) {
            const int partner = R0 + k + shift;
            if (partner < R0 || partner >= R1) {
                sum += kUnlike;
                continue;
            }
            const std::uint8_t *a = main.at(S + k), *b = repl.at(partner);
            std::uint64_t apart = 0, count = 0;
            for (std::size_t i = 0; i < kSmallPixels; i += kStep, count++)
                apart += static_cast<std::uint64_t>(std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])));
            sum += std::min(static_cast<double>(apart) / static_cast<double>(count), kUnlike);
        }
        return sum;
    };
    // from no shift outwards: of two that are as good, the smaller
    int best = 0;
    double least = unlike(0);
    for (int away = 1; away <= kFurthest; away++)
        for (const int shift : {away, -away})
            if (const double here = unlike(shift); here < least) {
                least = here;
                best = shift;
            }
    return best;
}

// Which frame of the replacement is frame k of the piece most like, looking
// `reach` frames either way? 0: its own partner. Nothing: it cannot be told
// (the picture does not move there, so its neighbours look the same).
std::optional<int> best_partner(const Frames &main, int main_frame, const Frames &repl, int repl_frame, int reach) {
    double best = 1e18, second = 1e18;
    int best_shift = 0;
    for (int shift = -reach; shift <= reach; shift++) {
        if (!repl.has(repl_frame + shift)) continue;
        const double d = distance(main.at(main_frame), repl.at(repl_frame + shift));
        if (d < best) {
            second = best;
            best = d;
            best_shift = shift;
        } else if (d < second) {
            second = d;
        }
    }
    if (second > 1e17) return std::nullopt;
    // clearly the nearest: a good deal nearer than the next nearest
    if (second < best * 1.2 + 0.4) return std::nullopt;
    return best_shift;
}

} // namespace

Result<Report> check(const Request &request, const Progress &progress, const std::atomic<bool> *cancel) {
    const auto say = [&](const std::string &what, int percent) {
        if (progress) progress(what, percent);
    };
    Report report;
    say("Reading the main file", 0);
    auto main = probe(request.main_file, cancel);
    if (!main) return std::unexpected(main.error());
    say("Reading the replacement file", 8);
    auto repl = probe(request.replacement_file, cancel);
    if (!repl) return std::unexpected(repl.error());
    report.main = std::move(*main);
    report.replacement = std::move(*repl);
    const FileInfo &m = report.main, &r = report.replacement;
    const auto m_total = static_cast<int>(m.shown_ms.size()), r_total = static_cast<int>(r.shown_ms.size());
    bool failed = false;
    const auto find = [&](std::string name, Verdict verdict, std::string text) {
        failed = failed || verdict == Verdict::Fail;
        report.findings.push_back({std::move(name), verdict, std::move(text)});
    };

    // ---- the two stretches ----
    const auto chapters = static_cast<int>(m.chapters.size());
    if (request.main_chapter < 1 || request.main_chapter > chapters) {
        find("Chapter", Verdict::Fail,
             std::format("The main file has {} chapter(s); there is no chapter {}.", chapters, request.main_chapter));
        return report;
    }
    report.main_first = frame_at(m, m.chapters[static_cast<std::size_t>(request.main_chapter - 1)].start_ns);
    report.main_end = request.main_chapter < chapters
                          ? frame_at(m, m.chapters[static_cast<std::size_t>(request.main_chapter)].start_ns)
                          : m_total;
    const auto r_chapters = static_cast<int>(r.chapters.size());
    if (r_chapters == 0) {
        report.replacement_first = 0;
        report.replacement_end = r_total;
    } else if (request.replacement_first < 1 || request.replacement_last < request.replacement_first ||
               request.replacement_last > r_chapters) {
        find("Chapter", Verdict::Fail,
             std::format("The replacement has {} chapter(s); chapters {} to {} cannot be used.", r_chapters,
                         request.replacement_first, request.replacement_last));
        return report;
    } else {
        report.replacement_first =
            frame_at(r, r.chapters[static_cast<std::size_t>(request.replacement_first - 1)].start_ns);
        report.replacement_end =
            request.replacement_last < r_chapters
                ? frame_at(r, r.chapters[static_cast<std::size_t>(request.replacement_last)].start_ns)
                : r_total;
    }
    if (report.main_first < 0 || report.main_end < 0 || report.replacement_first < 0 || report.replacement_end < 0) {
        find("Chapter", Verdict::Fail,
             "A chapter mark does not sit on the start of a frame, so the stretch cannot be told to the frame.");
        return report;
    }
    // as the chapter marks have them
    const int chapter_first = report.main_first, chapter_end = report.main_end, given_first = report.replacement_first,
              given_end = report.replacement_end;
    const int chapter_frames = chapter_end - chapter_first, given_frames = given_end - given_first;
    find("The chapters", chapter_frames > 0 && given_frames > 0 ? Verdict::Pass : Verdict::Fail,
         std::format("Main file: chapter {} is frames {} to {} ({} to {}), {} frames. Replacement: frames {} to {} ({} "
                     "to {}), {} frames.",
                     request.main_chapter, chapter_first, chapter_end - 1, frame_time(m, chapter_first),
                     frame_time(m, chapter_end), chapter_frames, given_first, given_end - 1, frame_time(r, given_first),
                     frame_time(r, given_end), given_frames));

    // ---- the same kind of video ----
    // A replacement that does not state its frame duration has it from its
    // frames' times, right to within a ms over the whole file.
    const bool same_pace = r.duration_stated
                               ? m.frame_duration_ns == r.frame_duration_ns
                               : std::abs(static_cast<double>(m.frame_duration_ns - r.frame_duration_ns)) <=
                                     1e6 / static_cast<double>(std::max<std::size_t>(r.shown_ms.size(), 2) - 1) + 1.0;
    if (m.codec_id != "V_MPEG4/ISO/AVC" || r.codec_id != "V_MPEG4/ISO/AVC")
        find("Video format", Verdict::Fail,
             std::format("Only H.264 video is handled so far (main: {}, replacement: {}).", m.codec, r.codec));
    else if (!m.duration_stated || m.frame_duration_ns <= 0)
        find("Video format", Verdict::Fail,
             "The main file's video track does not state how long a frame lasts (a file of varying frame rate, as a "
             "rule): not handled.");
    else if (m.width != r.width || m.height != r.height || !same_pace || m.pix_fmt != r.pix_fmt)
        find("Video format", Verdict::Fail,
             std::format("The two videos are not the same kind: {}x{} {} at {} ns a frame against {}x{} {} at {} ns.",
                         m.width, m.height, m.pix_fmt, m.frame_duration_ns, r.width, r.height, r.pix_fmt,
                         r.frame_duration_ns));
    else if (m.field_order != "progressive" || r.field_order != "progressive")
        find("Video format", Verdict::Fail,
             "Interlaced video is not handled: a frame there can be two separately stored fields.");
    else
        find("Video format", m.profile == r.profile && m.level == r.level ? Verdict::Pass : Verdict::Note,
             std::format("Both are H.264 {} level {}, {}x{}, {}, {:.3f} frames a second{}.", m.profile, m.level / 10.0,
                         m.width, m.height, m.pix_fmt, 1e9 / static_cast<double>(m.frame_duration_ns),
                         m.profile == r.profile && m.level == r.level
                             ? ""
                             : std::format(" (the replacement is {} level {}, which a player takes in its stride)",
                                           r.profile, r.level / 10.0)));

    if (failed) return report;

    // ---- the pictures ----
    constexpr int kReach = 12; // frames looked at either side of where a frame should be
    say("Decoding the main file's chapter", 15);
    const Frames mf = small_frames(m, chapter_first, chapter_frames, cancel);
    if (cancel && cancel->load()) return stop("stopped");
    say("Decoding the replacement", 55);
    const int r_from = std::max(given_first - kReach, 0), r_to = std::min(given_end + kReach, r_total);
    const Frames rf = small_frames(r, r_from, r_to - r_from, cancel);
    if (cancel && cancel->load()) return stop("stopped");
    if (mf.count != chapter_frames || rf.count != r_to - r_from) {
        find("Pictures", Verdict::Fail,
             std::format(
                 "The frames could not all be decoded ({} of {} of the main file's, {} of {} of the replacement's).",
                 mf.count, chapter_frames, rf.count, r_to - r_from));
        return report;
    }

    // ---- where the replacement sits on the main file's timeline ----
    // Chapter marks need not be at the same place in the two files: the
    // replacement may open with black the chapter does not have, and end
    // before the chapter's own closing black does. The main file's timeline
    // is kept: each of its frames is replaced by the frame that is its partner,
    // and a frame without one stays the main file's own, which only a black
    // frame may (there is nothing on it to replace).
    say("Finding where the replacement fits", 80);
    const int placed = find_shift(mf, chapter_first, chapter_frames, rf, given_first, given_end);
    int from_k = std::max(0, -placed),
        to_k = std::min(chapter_frames, given_frames - placed); // of the chapter's frames
    const auto both_black = [&](int k) {
        const int partner = given_first + k + placed;
        return is_black(mf.at(chapter_first + k)) && (!rf.has(partner) || is_black(rf.at(partner)));
    };
    int kept_picture = 0, first_kept_picture = -1;
    for (int k = 0; k < chapter_frames; k++)
        if ((k < from_k || k >= to_k) && !is_black(mf.at(chapter_first + k))) {
            if (first_kept_picture < 0) first_kept_picture = k;
            kept_picture++;
        }
    if (to_k <= from_k || kept_picture > 0) {
        find(
            "Frame count", Verdict::Fail,
            std::format("The replacement does not cover the chapter. Laid where its pictures fit best, it has no frame "
                        "for {} of the chapter's {} frames that show a picture, the first at {} (frame {}).",
                        kept_picture, chapter_frames, frame_time(m, chapter_first + std::max(first_kept_picture, 0)),
                        chapter_first + std::max(first_kept_picture, 0)));
        return report;
    }
    // A cut has to be on a key frame of both files. Where black lies at the
    // edge, in both, the cut may move into it: black stays black.
    const auto can_cut = [&](int k) {
        return cut_problem(m, chapter_first + k).empty() && cut_problem(r, given_first + k + placed).empty();
    };
    for (int k = from_k; k < to_k; k++) {
        if (can_cut(k)) {
            from_k = k;
            break;
        }
        if (!both_black(k)) break;
    }
    for (int k = to_k; k > from_k; k--) {
        if (can_cut(k)) {
            to_k = k;
            break;
        }
        if (!both_black(k - 1)) break;
    }
    report.main_first = chapter_first + from_k;
    report.main_end = chapter_first + to_k;
    report.replacement_first = given_first + from_k + placed;
    report.replacement_end = given_first + to_k + placed;
    const int S = report.main_first, E = report.main_end, R0 = report.replacement_first, R1 = report.replacement_end;
    const int piece = E - S;
    const bool whole = piece == chapter_frames && piece == given_frames;
    {
        std::string how;
        if (placed != 0)
            how += std::format(" The scene is {} frame(s) {} in the replacement than its chapter mark says.",
                               std::abs(placed), placed > 0 ? "later" : "earlier");
        if (from_k > 0)
            how += std::format(" The chapter's first {} frame(s) are black and stay the main file's own.", from_k);
        if (to_k < chapter_frames)
            how += std::format(" The chapter's last {} frame(s) are black and stay the main file's own.",
                               chapter_frames - to_k);
        find("Where it fits", Verdict::Pass,
             whole ? std::string("The two chapters fit each other whole, first frame to first frame and last to last.")
                   : std::format("Frames {} to {} of the main file ({} to {}) are replaced by frames {} to {} of the "
                                 "replacement.{}",
                                 S, E - 1, frame_time(m, S), frame_time(m, E), R0, R1 - 1, how));
    }
    find("Frame count", Verdict::Pass,
         std::format("{} frames are taken out and {} put in: nothing after the piece moves.", piece, R1 - R0));

    // ---- every cut on a key frame, nothing leaning across ----
    {
        std::vector<std::string> problems;
        const auto look = [&](const FileInfo &file, int frame, const char *where) {
            if (const std::string problem = cut_problem(file, frame); !problem.empty())
                problems.push_back(
                    std::format("{} (frame {} at {}): {}", where, frame, frame_time(file, frame), problem));
        };
        look(m, S, "where the piece starts in the main file");
        look(m, E, "where the piece ends in the main file");
        look(r, R0, "where the replacement starts");
        look(r, R1, "where the replacement ends");
        if (problems.empty())
            find("Cut points", Verdict::Pass,
                 "All four cuts fall on key frames, and no frame leans on one from the other side of a cut.");
        else
            find("Cut points", Verdict::Fail, "The video cannot be cut there without re-encoding: " + py::strip([&] {
                                                  std::string all;
                                                  for (const std::string &p : problems) all += p + "; ";
                                                  return all;
                                              }()));
    }
    if (failed) return report;
    say("Comparing the pictures", 90);

    // Every frame of the piece against its partner, counted from the piece's
    // first frame, and against the partner's neighbours: is it its own
    // partner it is most like?
    int own = 0, cannot_tell = 0, elsewhere = 0, first_off = -1, first_off_by = 0;
    std::map<int, int> off_by;
    std::vector<double> db(static_cast<std::size_t>(piece));
    for (int k = 0; k < piece; k++) {
        db[static_cast<std::size_t>(k)] = likeness_db(mf.at(S + k), rf.at(R0 + k));
        const auto partner = best_partner(mf, S + k, rf, R0 + k, 3);
        if (!partner) {
            cannot_tell++;
        } else if (*partner == 0) {
            own++;
        } else {
            elsewhere++;
            off_by[*partner]++;
            if (first_off < 0) {
                first_off = k;
                first_off_by = *partner;
            }
        }
    }
    // a frame or two that look more like a neighbour happen (a flash, a fade); a run of them is a piece out of step
    int longest_run = 0, run = 0, run_start = -1, worst_start = -1;
    for (int k = 0; k < piece; k++) {
        const auto partner = best_partner(mf, S + k, rf, R0 + k, 3);
        if (partner && *partner != 0) {
            if (run == 0) run_start = k;
            if (++run > longest_run) {
                longest_run = run;
                worst_start = run_start;
            }
        } else if (partner) {
            run = 0;
        }
    }
    const double share = own + elsewhere > 0 ? 100.0 * own / (own + elsewhere) : 0.0;
    if (own == 0 && elsewhere == 0)
        find("Frame for frame", Verdict::Note,
             "The picture hardly moves anywhere in the piece, so the pictures cannot tell whether it is in step.");
    else if (longest_run >= 4 || share < 97.0)
        find("Frame for frame", Verdict::Fail,
             std::format("The replacement is not in step with the chapter. Of the {} frames that can be told apart "
                         "from their neighbours, "
                         "{} ({:.1f}%) are most like their own partner and {} are most like another frame; from frame "
                         "{} of the piece "
                         "({}) on, {} frames in a row are {} frame(s) {}.",
                         own + elsewhere, own, share, elsewhere, worst_start,
                         frame_time(m, S + std::max(worst_start, 0)), longest_run, std::abs(first_off_by),
                         first_off_by > 0 ? "late in the replacement" : "early in the replacement"));
    else
        find("Frame for frame", Verdict::Pass,
             std::format(
                 "Counted from the piece's first frame, every frame pairs with the frame at the same place in the "
                 "replacement: of "
                 "the {} frames that can be told apart from their neighbours, {} ({:.1f}%) are most like their own "
                 "partner{}. "
                 "({} frames show a still picture, where neighbours look the same.)",
                 own + elsewhere, own, share,
                 elsewhere
                     ? std::format("; {} single frame(s) look more like a neighbour, none of them in a run", elsewhere)
                     : "",
                 cannot_tell));

    // A still picture cannot say where it belongs, but the frame on which it
    // changes can: every change of the replacement's picture must be on the
    // very same frame in the main file. With the changes in place, the frames
    // between two of them are as many in both, still or not, and so are those
    // before the first and after the last. (The replacement's changes: the
    // main file has more, its credits coming and going.)
    int changes = 0, misplaced = 0, first_misplaced = -1, first_change = -1, last_change = -1, longest_still = 0;
    {
        constexpr double kChange = 0.5; // what two encodes of one picture are apart is well below this
        constexpr double kClear = 0.25; // of the change itself: how much nearer to one side of it than to the other
        for (int k = 1; k < piece; k++) {
            const std::uint8_t *before = rf.at(R0 + k - 1), *after = rf.at(R0 + k);
            const double change = distance(before, after);
            if (change < kChange) continue;
            // + : the main file is on the same side of the change as the replacement; - : on the other
            const double was = (distance(mf.at(S + k - 1), after) - distance(mf.at(S + k - 1), before)) / change;
            const double is = (distance(mf.at(S + k), before) - distance(mf.at(S + k), after)) / change;
            if (was < -kClear || is < -kClear) {
                if (first_misplaced < 0) first_misplaced = k;
                misplaced++;
            } else if (was > kClear && is > kClear) {
                longest_still = std::max(longest_still, k - std::max(last_change, 0));
                if (first_change < 0) first_change = k;
                last_change = k;
                changes++;
            }
        }
        if (changes > 0) longest_still = std::max(longest_still, piece - last_change);
    }
    const bool in_order = changes > 0 && misplaced == 0;
    if (misplaced > 0)
        find("Changes in order", Verdict::Fail,
             std::format("{} of the replacement's {} picture changes are not on the same frame in the main file, the "
                         "first at frame {} of the piece ({}): the frames between the changes are not as many in both.",
                         misplaced, misplaced + changes, first_misplaced, frame_time(m, S + first_misplaced)));
    else if (changes == 0)
        find("Changes in order", Verdict::Note,
             "The picture does not change clearly anywhere in the piece, so there is nothing to count between.");
    else
        find(
            "Changes in order", Verdict::Pass,
            std::format("Every one of the replacement's {} picture changes is on the very same frame in the main file, "
                        "so the frames between them are as many in both. The longest stretch without a change is {} "
                        "frame(s).",
                        changes, longest_still));

    // The two joins: the whole first and last second moved a frame at a time. Where does it fit best?
    const auto fit = [&](int from, int frames) {
        double best = 1e18, second = 1e18;
        int best_shift = 0;
        for (int shift = -kReach; shift <= kReach; shift++) {
            double sum = 0;
            int counted = 0;
            for (int k = from; k < from + frames; k++)
                if (rf.has(R0 + k + shift)) {
                    sum += distance(mf.at(S + k), rf.at(R0 + k + shift));
                    counted++;
                }
            if (counted < frames / 2) continue;
            const double mean = sum / counted;
            if (mean < best) {
                second = best;
                best = mean;
                best_shift = shift;
            } else if (mean < second) {
                second = mean;
            }
        }
        return std::pair(best_shift, second >= best * 1.2 + 0.4);
    };
    const int window = std::min(24, piece);
    for (const bool start : {true, false}) {
        const char *name = start ? "Start of the piece" : "End of the piece";
        const auto [shift, clear] = fit(start ? 0 : piece - window, window);
        // black frames the replacement has at this edge where the main file has picture
        int black = 0;
        for (int i = 0; i < piece; i++) {
            const int k = start ? i : piece - 1 - i;
            if (is_black(rf.at(R0 + k)) && !is_mostly_black(mf.at(S + k))) // (credits over black: not missing)
                black++;
            else
                break;
        }
        const double edge_db = db[static_cast<std::size_t>(start ? 0 : piece - 1)];
        if (black > 0)
            find(name, Verdict::Fail,
                 std::format("The replacement has {} black frame(s) at its {} where the main file has picture.", black,
                             start ? "start" : "end"));
        else if (clear && shift != 0)
            find(name, Verdict::Fail,
                 std::format("The {} second fits best with the replacement moved {} frame(s) {}: its {} frame is not "
                             "the {} frame taken out.",
                             start ? "first" : "last", std::abs(shift), shift > 0 ? "later" : "earlier",
                             start ? "first" : "last", start ? "first" : "last"));
        else
            find(name, clear || in_order ? Verdict::Pass : Verdict::Note,
                 std::format("The {} frame put in is the {} frame taken out ({:.1f} dB alike){}.",
                             start ? "first" : "last", start ? "first" : "last", edge_db,
                             clear ? std::format("; moving the replacement a frame either way fits the {} second worse",
                                                 start ? "first" : "last")
                             : in_order
                                 ? std::format("; the picture holds still here, and the {} change, {} frame(s) {}, is "
                                               "on the same frame in both",
                                               start ? "first" : "last", start ? first_change : piece - last_change,
                                               start ? "on" : "before the end")
                                 : std::string("; the picture holds still here and changes nowhere, so nothing can "
                                               "confirm it")));
    }

    // Black frames, over the whole piece, place by place: a run of black
    // before a picture must be as long in both. Black in one and a picture in
    // the other is a failure either way round. The one thing let through, as
    // a note: black in the replacement where the main file is black but for
    // a little (credits over black, which is what the replacement is for).
    {
        int main_black = 0, mismatched = 0, first_bad = -1, over_black = 0, first_over = -1;
        bool bad_is_main_black = false;
        for (int k = 0; k < piece; k++) {
            const bool mb = is_black(mf.at(S + k)), rb = is_black(rf.at(R0 + k));
            main_black += mb;
            if (mb == rb) continue;
            if (rb && is_mostly_black(mf.at(S + k))) {
                if (first_over < 0) first_over = k;
                over_black++;
                continue;
            }
            if (first_bad < 0) {
                first_bad = k;
                bad_is_main_black = mb;
            }
            mismatched++;
        }
        if (mismatched > 0)
            find("Black frames", Verdict::Fail,
                 std::format("{} frame(s) are black in one file and a picture in the other, the first at frame {} of "
                             "the piece ({}), black in the {}: the black runs are not the same length in both.",
                             mismatched, first_bad, frame_time(m, S + first_bad),
                             bad_is_main_black ? "main file" : "replacement"));
        else if (over_black > 0)
            find("Black frames", Verdict::Note,
                 std::format("The main file's {} black frame(s) are black at the same places in the replacement. {} "
                             "frame(s) are black in the replacement where the main file is black with a little over it "
                             "(credits over black), the first at frame {} of the piece ({}).",
                             main_black, over_black, first_over, frame_time(m, S + first_over)));
        else
            find("Black frames", Verdict::Pass,
                 main_black
                     ? std::format("The piece's {} black frame(s) are black at the very same places in both files.",
                                   main_black)
                     : std::string("Neither file has a black frame in the piece."));
    }

    // ---- the main file's other tracks: each is taken out and put into the new file anew ----
    {
        std::string list, cannot;
        int delayed = 0;
        for (const TrackInfo &t : m.tracks) {
            if (t.id == m.video_track) continue;
            if (!extension_for(t))
                cannot += std::format("{}track {} ({} {})", cannot.empty() ? "" : ", ", t.id, t.type, t.codec_id);
            delayed += t.type == "audio" && t.start_ns != 0;
            list += std::format("{}{} {} [{}] starting at {:.3f} ms", list.empty() ? "" : "; ", t.type, t.codec_id,
                                t.language, static_cast<double>(t.start_ns) / 1e6);
        }
        if (!cannot.empty())
            find("Other tracks", Verdict::Fail,
                 "Cannot be taken out of the main file as a file of its own and put back: " + cannot + ".");
        else if (!list.empty())
            find(
                "Other tracks", Verdict::Pass,
                std::format("{} other track(s), each taken out whole and put into the new file at its own start{}: {}.",
                            m.tracks.size() - 1, delayed ? " (a delay is kept)" : "", list));
        if (m.has_tags)
            find(
                "Tags", Verdict::Note,
                "The main file has tags; they are not carried into the new file (mkvmerge writes its own statistics).");
    }

    // what of the replacement is not used, for the record
    {
        std::string text;
        const auto left = [&](const char *where, int first, int end) {
            if (end <= first) return;
            int looked = 0, black = 0;
            for (int f = first; f < end; f++)
                if (rf.has(f)) {
                    looked++;
                    black += is_black(rf.at(f));
                }
            text += std::format("{}{} frame(s) {} the piece{}", text.empty() ? "" : ", and ", end - first, where,
                                looked == 0            ? ""
                                : black == end - first ? " (all black)"
                                : black == looked && looked < end - first
                                    ? std::format(" (the {} nearest are black)", looked)
                                : black == 0 ? " (a picture, not black)"
                                             : std::format(" ({} of the {} nearest are black)", black, looked));
        };
        left("before", 0, R0);
        left("after", R1, r_total);
        if (!text.empty()) find("Left out", Verdict::Note, "Of the replacement, not used: " + text + ".");
    }

    // where the two files' pictures differ (credits, mostly)
    constexpr double kAlike = 38.0;
    int from = -1;
    double sum = 0;
    for (int k = 0; k <= piece; k++) {
        const bool differs = k < piece && db[static_cast<std::size_t>(k)] < kAlike;
        if (k < piece && !differs) report.frames_alike++;
        if (differs) {
            if (from < 0) {
                from = k;
                sum = 0;
            }
            sum += db[static_cast<std::size_t>(k)];
        } else if (from >= 0) {
            // a gap of a few alike frames does not end a stretch of credits
            int gap = 0;
            while (k + gap < piece && db[static_cast<std::size_t>(k + gap)] >= kAlike && gap < 4) gap++;
            if (k + gap < piece && gap < 4) continue;
            int last = k - 1;
            while (db[static_cast<std::size_t>(last)] >= kAlike) last--;
            report.differing.push_back({from, last, sum / (last - from + 1)});
            from = -1;
        }
    }
    find("Pictures that differ", Verdict::Note,
         std::format("{} of the {} frames are the same picture in both files; {} differ, in {} stretch(es) (credits "
                     "over the picture, "
                     "as a rule).",
                     report.frames_alike, piece, piece - report.frames_alike, report.differing.size()));

    report.ready = !failed;
    say(report.ready ? "Ready" : "Not possible as it is", 100);
    return report;
}

std::vector<std::uint8_t> frame_picture(const FileInfo &file, int frame, int width, int height,
                                        const std::atomic<bool> *cancel) {
    if (frame < 0 || frame >= static_cast<int>(file.shown_ms.size())) return {};
    std::vector<std::string> args = {ours("ffmpeg"), "-nostdin", "-v", "error"};
    if (frame > 0) args.insert(args.end(), {"-ss", seek_seconds(file, frame)});
    args.insert(args.end(), {"-i", file.path, "-map", "0:v:0", "-frames:v", "1", "-vf",
                             std::format("scale={}:{}", width, height), "-pix_fmt", "rgb24", "-f", "rawvideo", "-"});
    std::vector<std::uint8_t> pixels;
    run_capture(args, cancel, [&](std::string_view bytes) { pixels.insert(pixels.end(), bytes.begin(), bytes.end()); });
    if (pixels.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3) return {};
    return pixels;
}

} // namespace rtk::segment_replacer
