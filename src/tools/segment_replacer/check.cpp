// What is read of the two files and everything that is checked before a
// replacement is made (segment_replacer.h).

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <set>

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
constexpr int kTinyWidth = 48, kTinyHeight = 27; // for finding a scene in a whole film: a picture is 1.3 KB
constexpr std::size_t kSmallPixels = static_cast<std::size_t>(kSmallWidth) * kSmallHeight;

struct Frames {
    int first = 0, count = 0;        // the frames held: [first, first + count)
    std::size_t size = kSmallPixels; // points a picture
    std::vector<std::uint8_t> pixels;
    const std::uint8_t *at(int frame) const { return pixels.data() + static_cast<std::size_t>(frame - first) * size; }
    bool has(int frame) const { return frame >= first && frame < first + count; }
};

// The time to seek to so that decoding starts on that frame: half a frame before it.
std::string seek_seconds(const FileInfo &file, int frame) {
    const double ms = static_cast<double>(file.shown_ms[static_cast<std::size_t>(frame)]) -
                      static_cast<double>(file.frame_duration_ns) / 2e6;
    return std::format("{:.6f}", std::max(ms, 0.0) / 1000.0);
}

Frames small_frames(const FileInfo &file, int first, int count, const std::atomic<bool> *cancel, bool tiny = false,
                    const std::function<void(int)> &each = {}) {
    const int width = tiny ? kTinyWidth : kSmallWidth, height = tiny ? kTinyHeight : kSmallHeight;
    Frames frames;
    frames.first = first;
    frames.size = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::vector<std::string> args = {ours("ffmpeg"), "-nostdin", "-v", "error"};
    if (first > 0) args.insert(args.end(), {"-ss", seek_seconds(file, first)});
    args.insert(args.end(), {"-i", file.path, "-map", "0:v:0", "-frames:v", std::to_string(count), "-vf",
                             std::format("scale={}:{}:flags=area,format=gray", width, height), "-fps_mode",
                             "passthrough", "-f", "rawvideo", "-"});
    frames.pixels.reserve(static_cast<std::size_t>(count) * frames.size);
    int told = 0;
    run_capture(args, cancel, [&](std::string_view bytes) {
        frames.pixels.insert(frames.pixels.end(), bytes.begin(), bytes.end());
        if (const int have = static_cast<int>(frames.pixels.size() / frames.size); each && have - told >= 240) {
            told = have;
            each(have);
        }
    });
    frames.count = static_cast<int>(frames.pixels.size() / frames.size);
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

bool is_black(const std::uint8_t *a, std::size_t size = kSmallPixels) {
    double sum = 0, squares = 0;
    for (std::size_t i = 0; i < size; i++) {
        sum += a[i];
        squares += static_cast<double>(a[i]) * a[i];
    }
    const double mean = sum / static_cast<double>(size);
    return mean < 24.0 && squares / static_cast<double>(size) - mean * mean < 9.0;
}

// Black, and not one point of it a little less so: a line of small text over black is not that.
bool is_empty(const std::uint8_t *a, std::size_t size = kSmallPixels) {
    return std::all_of(a, a + size, [](std::uint8_t v) { return v <= 12; });
}

// Is `over` the picture `under` with something written over it (credits)? Four
// fifths of its points are then the very same. Over the black of four real
// discs it is 95 of 100 and more; a dark shot (a cave) has 11 of 100 in common
// with black.
bool is_written_over(const std::uint8_t *over, const std::uint8_t *under) {
    std::size_t same = 0;
    for (std::size_t i = 0; i < kSmallPixels; i++)
        same += std::abs(static_cast<int>(over[i]) - static_cast<int>(under[i])) <= 4;
    return same * 5 >= kSmallPixels * 4;
}

// How far apart two pictures are where they are the furthest apart: the largest mean difference of any 4 x 4 of their
// points (40 x 40 of a full HD picture). A line of small text is lost in a mean over the whole picture, and is not
// here.
double patch_difference(const std::uint8_t *a, const std::uint8_t *b) {
    constexpr int kPatch = 4;
    int most = 0;
    for (int y = 0; y + kPatch <= kSmallHeight; y += kPatch)
        for (int x = 0; x + kPatch <= kSmallWidth; x += kPatch) {
            int sum = 0;
            for (int v = 0; v < kPatch; v++)
                for (int u = 0; u < kPatch; u++) {
                    const auto i = static_cast<std::size_t>((y + v) * kSmallWidth + x + u);
                    sum += std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i]));
                }
            most = std::max(most, sum);
        }
    return static_cast<double>(most) / (kPatch * kPatch);
}

// Where a scene is in the main file: its frame f is the main file's f + place. The scene's frames, spread over all of
// it, are laid over the main file's at every place; where they are most alike is it. Black frames say nothing and are
// passed over. What is found is only a proposal: the checks after it judge every frame at that place.
struct Place {
    int place = 0;
    double unlike = 1e9; // the mean difference there
    double alike = 0;    // the share of the frames that are the same picture there
};
std::optional<Place> find_place(const Frames &main, const Frames &scene) {
    constexpr double kUnlike = 30.0; // no pair counts for more than this: credits must not outweigh the picture
    std::vector<int> shown;
    for (int f = scene.first; f < scene.first + scene.count; f++)
        if (!is_black(scene.at(f), scene.size)) shown.push_back(f);
    if (shown.empty() || main.count == 0) return std::nullopt;
    const auto spread = [&](std::int64_t most) {
        std::vector<int> some;
        const auto n = static_cast<std::int64_t>(shown.size());
        for (std::int64_t i = 0; i < std::min(n, most); i++)
            some.push_back(shown[static_cast<std::size_t>(n <= most ? i : i * n / most)]);
        return some;
    };
    const auto unlike = [&](int place, const std::vector<int> &samples, std::size_t step, double enough) {
        double sum = 0;
        const double limit = enough * static_cast<double>(samples.size());
        for (const int f : samples) {
            if (!main.has(f + place)) {
                sum += kUnlike;
            } else {
                const std::uint8_t *a = main.at(f + place), *b = scene.at(f);
                std::uint64_t apart = 0, count = 0;
                for (std::size_t i = 0; i < main.size; i += step, count++)
                    apart += static_cast<std::uint64_t>(std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])));
                sum += std::min(static_cast<double>(apart) / static_cast<double>(count), kUnlike);
            }
            if (sum > limit) break; // no need to know how much worse
        }
        return sum / static_cast<double>(samples.size());
    };
    // first every place, roughly (some frames, some of their points) ...
    const std::vector<int> few = spread(120), many = spread(600);
    std::vector<std::pair<double, int>> rough;
    double so_far = kUnlike;
    for (int place = main.first - shown.back(); place < main.first + main.count - shown.front(); place++) {
        const double here = unlike(place, few, 7, std::min(kUnlike, so_far * 3 + 2));
        so_far = std::min(so_far, here);
        rough.emplace_back(here, place);
    }
    std::stable_sort(rough.begin(), rough.end(), [](const auto &x, const auto &y) { return x.first < y.first; });
    // ... then the best of them and their neighbours closely
    std::set<int> close;
    for (std::size_t i = 0; i < rough.size() && i < 24; i++)
        for (int around = -3; around <= 3; around++) close.insert(rough[i].second + around);
    Place best;
    for (const int place : close)
        if (const double here = unlike(place, many, 1, kUnlike); here < best.unlike) best = {place, here};
    std::size_t same = 0;
    for (const int f : many) {
        if (!main.has(f + best.place)) continue;
        // the same picture, whatever is written over some of it: four fifths of its points are
        const std::uint8_t *a = main.at(f + best.place), *b = scene.at(f);
        std::size_t points = 0;
        for (std::size_t i = 0; i < main.size; i++)
            points += std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])) <= 8;
        same += points * 5 >= main.size * 4;
    }
    best.alike = static_cast<double>(same) / static_cast<double>(many.size());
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

namespace {

struct Found {
    const Progress &progress;
    const std::atomic<bool> *cancel;
    int from_percent, to_percent; // of the whole that this part of the work is
    void say(const std::string &what, int percent) const {
        if (progress) progress(what, from_percent + (to_percent - from_percent) * percent / 100);
    }
    bool stopped() const { return cancel && cancel->load(); }
};

// One scene: where it goes, and whether it can go there. tiny: the main file's frames it is looked for in.
void check_part(const FileInfo &m, const Frames &tiny, const Part &part, Placed &placed, const Found &work) {
    const FileInfo &r = placed.replacement;
    const auto m_total = static_cast<int>(m.shown_ms.size()), r_total = static_cast<int>(r.shown_ms.size());
    const std::atomic<bool> *cancel = work.cancel;
    bool failed = false;
    const auto find = [&](std::string name, Verdict verdict, std::string text) {
        failed = failed || verdict == Verdict::Fail;
        placed.findings.push_back({std::move(name), verdict, std::move(text)});
    };
    const auto say = [&](const std::string &what, int percent) { work.say(what, percent); };

    // ---- which frames of the scene's file ----
    int given_first = 0, given_end = r_total;
    const auto r_chapters = static_cast<int>(r.chapters.size());
    if (part.use_first > 0 && r_chapters > 0) {
        const int last = std::max(part.use_last, part.use_first);
        if (last > r_chapters) {
            find("Chapter", Verdict::Fail,
                 std::format("The replacement has {} chapter(s); chapters {} to {} cannot be used.", r_chapters,
                             part.use_first, last));
            return;
        }
        given_first = frame_at(r, r.chapters[static_cast<std::size_t>(part.use_first - 1)].start_ns);
        given_end = last < r_chapters ? frame_at(r, r.chapters[static_cast<std::size_t>(last)].start_ns) : r_total;
        if (given_first < 0 || given_end <= given_first) {
            find("Chapter", Verdict::Fail,
                 "A chapter mark of the replacement does not sit on the start of a frame, so its chapters cannot be "
                 "told "
                 "to the frame. Use the whole file.");
            return;
        }
    }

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

    if (failed) return;

    // ---- where the scene is in the main file ----
    say("Finding where the scene is", 5);
    const Frames tiny_scene = small_frames(r, given_first, given_end - given_first, cancel, true);
    if (work.stopped()) return;
    const auto found = find_place(tiny, tiny_scene);
    // (not that they are all alike: a scene that is there but has a frame too few is for the checks after this to
    // judge)
    if (!found || found->alike < 0.25) {
        find("Where it fits", Verdict::Fail,
             !found ? std::string("The scene shows nothing but black.")
                    : std::format(
                          "The scene is not in {}: at the best place only {:.0f}% of its frames are the same picture.",
                          part.chapter > 0 ? std::format("or around chapter {} of the main file", part.chapter)
                                           : std::string("the main file"),
                          found->alike * 100));
        return;
    }
    const int place = found->place; // frame f of the scene's file is the main file's f + place

    // ---- the pictures ----
    constexpr int kReach = 12; // frames looked at either side of where a frame should be
    say("Decoding the scene", 15);
    const int r_from = std::max(given_first - kReach, 0), r_to = std::min(given_end + kReach, r_total);
    const Frames rf = small_frames(r, r_from, r_to - r_from, cancel);
    if (work.stopped()) return;
    say("Decoding the main file there", 50);
    const int m_from = std::max(given_first + place, 0), m_to = std::min(given_end + place, m_total);
    const Frames mf = small_frames(m, m_from, m_to - m_from, cancel);
    if (work.stopped()) return;
    if (mf.count != m_to - m_from || rf.count != r_to - r_from) {
        find("Pictures", Verdict::Fail,
             std::format(
                 "The frames could not all be decoded ({} of {} of the main file's, {} of {} of the replacement's).",
                 mf.count, m_to - m_from, rf.count, r_to - r_from));
        return;
    }

    // ---- from which frame to which ----
    // From the scene's first picture to its last. The black a scene's file has
    // before and after it is not part of it: there the main file keeps its own
    // frames. But where the main file has credits over black, the scene's
    // black is what they are replaced with.
    const int low = m_from - place, high = m_to - place; // the scene's frames that have a partner
    int first = low, last = high;                        // of the scene's file; last is one past
    while (first < high && is_black(rf.at(first))) first++;
    while (last > first && is_black(rf.at(last - 1))) last--;
    const auto credits_over_black = [&](int f) {
        const std::uint8_t *picture = mf.at(f + place);
        return is_black(rf.at(f)) && !is_empty(picture) && is_written_over(picture, rf.at(f));
    };
    while (last < high && credits_over_black(last)) last++;
    while (first > low && credits_over_black(first - 1)) first--;
    // and no further than was asked for
    const auto frame_from = [&](std::int64_t ms) {
        return static_cast<int>(std::lower_bound(m.shown_ms.begin(), m.shown_ms.end(), ms) - m.shown_ms.begin()) -
               place;
    };
    const bool from_asked = part.from_ms >= 0 && frame_from(part.from_ms) > first,
               to_asked = part.to_ms >= 0 && frame_from(part.to_ms) < last;
    if (from_asked) first = std::min(frame_from(part.from_ms), last);
    if (to_asked) last = std::max(frame_from(part.to_ms), first);
    // A cut has to be on a key frame of both files. Where the scene itself
    // begins or ends between two, the cut may go out into its black (which the
    // checks below then hold against what the main file has there). Where less
    // of it was asked for, the cut goes in, so that no more is replaced.
    const auto can_cut = [&](int f) { return cut_problem(m, f + place).empty() && cut_problem(r, f).empty(); };
    if (from_asked) {
        for (int f = first; f < last; f++)
            if (can_cut(f)) {
                first = f;
                break;
            }
    } else {
        for (int f = first; f >= low && (f == first || is_black(rf.at(f))); f--)
            if (can_cut(f)) {
                first = f;
                break;
            }
    }
    if (to_asked) {
        for (int f = last; f > first; f--)
            if (can_cut(f)) {
                last = f;
                break;
            }
    } else {
        for (int f = last; f <= high && (f == last || is_black(rf.at(f - 1))); f++)
            if (can_cut(f)) {
                last = f;
                break;
            }
    }
    placed.main_first = first + place;
    placed.main_end = last + place;
    placed.replacement_first = first;
    placed.replacement_end = last;
    const int S = placed.main_first, E = placed.main_end, R0 = first, R1 = last, piece = E - S;
    if (piece <= 0) {
        find("Frame count", Verdict::Fail, "With the times given nothing of the scene is left to put in.");
        return;
    }
    {
        // which chapters that is in, for whoever goes by them
        const auto chapter_of = [&](int frame) {
            int number = 0;
            for (const Chapter &c : m.chapters)
                number += static_cast<double>(c.start_ns) / 1e6 <=
                          static_cast<double>(m.shown_ms[static_cast<std::size_t>(frame)]) + 1.0;
            return number;
        };
        const int c1 = chapter_of(S), c2 = chapter_of(E - 1);
        std::string text =
            std::format("Frames {} to {} of the main file ({} to {}) are replaced by frames {} to {} of the "
                        "replacement.",
                        S, E - 1, frame_time(m, S), frame_time(m, E), R0, R1 - 1);
        if (c1 > 0)
            text += c1 == c2 ? std::format(" That is in chapter {}.", c1)
                             : std::format(" That is in chapters {} to {}.", c1, c2);
        if (from_asked) text += " Before that the main file keeps its own frames, as asked.";
        if (to_asked) text += " After that the main file keeps its own frames, as asked.";
        find("Where it fits", Verdict::Pass, text);
    }
    if (part.chapter > 0 && !from_asked && !to_asked) {
        // with a chapter named, all it shows is to be replaced
        const auto number = static_cast<std::size_t>(part.chapter);
        const int c_first = frame_at(m, m.chapters[number - 1].start_ns),
                  c_end = number < m.chapters.size() ? frame_at(m, m.chapters[number].start_ns) : m_total;
        int uncovered = 0, at = -1;
        for (int f = std::max(c_first, tiny.first); f < c_end && tiny.has(f); f++)
            if ((f < S || f >= E) && !is_empty(tiny.at(f), tiny.size)) {
                if (at < 0) at = f;
                uncovered++;
            }
        if (uncovered > 0) {
            find("Chapter", Verdict::Fail,
                 std::format(
                     "The scene does not cover chapter {}: {} frame(s) of it that show something are not replaced, the "
                     "first at {} (frame {}).",
                     part.chapter, uncovered, frame_time(m, at), at));
            return;
        }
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
    if (failed) return;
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
            if (is_black(rf.at(R0 + k)) &&
                !is_written_over(mf.at(S + k), rf.at(R0 + k))) // (credits over black: not missing)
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
            if (rb && is_written_over(mf.at(S + k), rf.at(R0 + k))) {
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
                 std::format(
                     "{}{} frame(s) are black in the replacement where the main file is black with a little over it "
                     "(credits over black), the first at frame {} of the piece ({}).",
                     main_black > 0 ? std::format("The main file's {} black frame(s) are black at the same "
                                                  "places in the replacement. ",
                                                  main_black)
                                    : std::string(),
                     over_black, first_over, frame_time(m, S + first_over)));
        else
            find("Black frames", Verdict::Pass,
                 main_black
                     ? std::format("The piece's {} black frame(s) are black at the very same places in both files.",
                                   main_black)
                     : std::string("Neither file has a black frame in the piece."));
    }

    // what of the replacement is not used, for the record
    {
        std::string text;
        const auto left = [&](const char *where, int begin, int end) {
            if (end <= begin) return;
            int looked = 0, black = 0;
            for (int f = begin; f < end; f++)
                if (rf.has(f)) {
                    looked++;
                    black += is_black(rf.at(f));
                }
            text += std::format("{}{} frame(s) {} the piece{}", text.empty() ? "" : ", and ", end - begin, where,
                                looked == 0            ? ""
                                : black == end - begin ? " (all black)"
                                : black == looked && looked < end - begin
                                    ? std::format(" (the {} nearest are black)", looked)
                                : black == 0 ? " (a picture, not black)"
                                             : std::format(" ({} of the {} nearest are black)", black, looked));
        };
        left("before", 0, R0);
        left("after", R1, r_total);
        if (!text.empty()) find("Left out", Verdict::Note, "Of the replacement, not used: " + text + ".");
    }

    // where the two files' pictures differ: credits mostly, but a title, a sign or an eyecatch is one of these too, and
    // only whoever looks at them can tell
    {
        constexpr double kDiffers = 5.0;
        int from = -1, until = -1, clearest = -1;
        double most = 0;
        const auto end_stretch = [&] {
            if (from >= 0) placed.differing.push_back({from, until, clearest});
            from = -1;
            most = 0;
        };
        for (int k = 0; k < piece; k++) {
            const double apart = patch_difference(mf.at(S + k), rf.at(R0 + k));
            if (apart < kDiffers) {
                placed.frames_alike++;
                if (from >= 0 && k - until > 6) end_stretch(); // (a few alike frames do not end a stretch)
                continue;
            }
            if (from < 0) from = k;
            until = k;
            if (apart > most) {
                most = apart;
                clearest = k;
            }
        }
        end_stretch();
        find("Pictures that differ", Verdict::Note,
             std::format(
                 "{} of the {} frames are the same picture in both files; {} differ, in {} stretch(es). Look at them: "
                 "credits are what is to go, a title or a sign may not be.",
                 placed.frames_alike, piece, piece - placed.frames_alike, placed.differing.size()));
    }
    placed.ready = !failed;
}

} // namespace

Result<Report> check(const Request &request, const Progress &progress, const std::atomic<bool> *cancel) {
    const auto is_stopped = [&] { return cancel && cancel->load(); };
    Report report;
    bool failed = false;
    const auto find = [&](std::string name, Verdict verdict, std::string text) {
        failed = failed || verdict == Verdict::Fail;
        report.findings.push_back({std::move(name), verdict, std::move(text)});
    };
    if (request.parts.empty()) return stop("There is no scene to put in.");
    for (const Part &part : request.parts) {
        std::error_code ignored; // (a file that is not there is told of when it is read)
        if (std::filesystem::equivalent(part.file, request.main_file, ignored))
            return stop(
                std::format("{} is the episode itself, and is in the list of scenes too.", py::basename(part.file)));
    }
    if (progress) progress("Reading the main file", 0);
    auto main = probe(request.main_file, cancel);
    if (!main) return std::unexpected(main.error());
    report.main = std::move(*main);
    const FileInfo &m = report.main;
    const auto m_total = static_cast<int>(m.shown_ms.size());
    for (const Part &part : request.parts) {
        if (progress) progress(std::format("Reading {}", py::basename(part.file)), 2);
        auto scene = probe(part.file, cancel);
        if (!scene) return std::unexpected(scene.error());
        report.parts.emplace_back().replacement = std::move(*scene);
        if (is_stopped()) return stop("stopped");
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

    // ---- the main file's frames, tiny: what the scenes are looked for in ----
    // The whole file when a scene can be anywhere; or else around the chapters that were named, as far as a scene
    // reaches.
    int from = m_total, to = 0;
    for (std::size_t i = 0; i < request.parts.size(); i++) {
        const int chapter = request.parts[i].chapter,
                  length = static_cast<int>(report.parts[i].replacement.shown_ms.size());
        if (chapter <= 0) {
            from = 0;
            to = m_total;
            continue;
        }
        const auto number = static_cast<std::size_t>(chapter);
        if (number > m.chapters.size()) {
            report.parts[i].findings.push_back(
                {"Chapter", Verdict::Fail,
                 std::format("The main file has {} chapter(s); there is no chapter {}.", m.chapters.size(), chapter)});
            return report;
        }
        const int c_first = frame_at(m, m.chapters[number - 1].start_ns),
                  c_end = number < m.chapters.size() ? frame_at(m, m.chapters[number].start_ns) : m_total;
        if (c_first < 0 || c_end < 0) {
            report.parts[i].findings.push_back(
                {"Chapter", Verdict::Fail,
                 "The chapter's mark does not sit on the start of a frame. Let the scene be found without a chapter."});
            return report;
        }
        from = std::min(from, std::max(0, c_first - length));
        to = std::max(to, std::min(m_total, c_end + length));
    }
    const Frames tiny = small_frames(m, from, to - from, cancel, true, [&](int have) {
        if (progress) progress("Looking through the main file", 4 + 41 * have / std::max(to - from, 1));
    });
    if (is_stopped()) return stop("stopped");

    for (std::size_t i = 0; i < request.parts.size(); i++) {
        const int each = 55 / static_cast<int>(request.parts.size()), at = 45 + each * static_cast<int>(i);
        check_part(m, tiny, request.parts[i], report.parts[i], Found{progress, cancel, at, at + each});
        if (is_stopped()) return stop("stopped");
        failed = failed || !report.parts[i].ready;
    }
    // two scenes cannot both have a frame
    for (std::size_t i = 0; i < report.parts.size(); i++)
        for (std::size_t j = i + 1; j < report.parts.size(); j++) {
            const Placed &a = report.parts[i], &b = report.parts[j];
            if (a.ready && b.ready && a.main_first < b.main_end && b.main_first < a.main_end)
                find("The parts together", Verdict::Fail,
                     std::format("{} and {} go to the same place of the main file: both have the frames {} to {}.",
                                 py::basename(a.replacement.path), py::basename(b.replacement.path),
                                 std::max(a.main_first, b.main_first), std::min(a.main_end, b.main_end) - 1));
        }
    report.ready = !failed;
    if (progress) progress(report.ready ? "Ready" : "Not possible as it is", 100);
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
