#include "tools/mkv_splitter/mkv_splitter.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <set>

#include <json.hpp>

#include "base/process.h"
#include "base/pyos.h"
#include "base/pystats.h"
#include "base/pytext.h"
#include "base/xml.h"

namespace rtk::mkv_splitter {

namespace {

using nlohmann::json;

constexpr std::array<std::string_view, 8> kModes = {kTimeBased,    kPattern,       kStatGap,        kShortest,
                                                    kEpisodeCount, kRemoveFromEnd, kManualChapters, kManualTimestamps};

// A problem the analysis stops at. The Python code raises there, and its
// window shows the exception's text alone.
std::unexpected<Error> stop(std::string text) {
    return fail(Msg::None, std::move(text));
}

bool all_digits(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::optional<std::int64_t> whole(std::string_view text) {
    if (!all_digits(text)) return std::nullopt;
    std::int64_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc() || end != text.data() + text.size()) return std::nullopt;
    return value;
}

std::vector<std::string_view> split_on(std::string_view text, char sep) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    for (;;) {
        const std::size_t end = text.find(sep, start);
        parts.push_back(text.substr(start, end == std::string_view::npos ? end : end - start));
        if (end == std::string_view::npos) return parts;
        start = end + 1;
    }
}

// Python's x // y and x % y for floats.
double py_mod(double x, double y) {
    double m = std::fmod(x, y);
    if (m != 0 && ((y < 0) != (m < 0))) m += y;
    return m;
}
double py_floordiv(double x, double y) {
    const double m = std::fmod(x, y);
    double div = (x - m) / y;
    if (m != 0 && ((y < 0) != (m < 0))) div -= 1.0;
    if (div == 0) return std::copysign(0.0, x / y);
    double floored = std::floor(div);
    if (div - floored > 0.5) floored += 1.0;
    return floored;
}

// A timedelta: whole microseconds.
using Micros = std::int64_t;
double total_seconds(Micros us) {
    return static_cast<double>(us) / 1e6;
}
// timedelta(microseconds=x)
Micros micros_from(double microseconds) {
    return py::round_half_even(microseconds);
}
// timedelta(seconds=x)
Micros micros_from_seconds(double seconds) {
    double whole_part = 0;
    const double frac = std::modf(seconds, &whole_part);
    return static_cast<Micros>(whole_part) * 1000000 + py::round_half_even(frac * 1e6);
}

// "HH:MM:SS.nnnnnnnnn" as a timedelta (what is past the microsecond is cut off).
Result<Micros> parse_time(std::string_view text) {
    const auto parts = split_on(text, ':');
    const auto bad = [&] { return stop(std::format("invalid chapter time '{}'", text)); };
    if (parts.size() < 3) return bad();
    const auto h = whole(parts[0]), m = whole(parts[1]);
    if (!h || !m) return bad();
    std::string_view s = parts[2], frac = "0";
    if (const std::size_t dot = s.find('.'); dot != std::string_view::npos) {
        frac = s.substr(dot + 1);
        s = s.substr(0, dot);
        if (frac.find('.') != std::string_view::npos) return bad();
    }
    std::string six(frac.substr(0, 6));
    if (parts[2].find('.') != std::string_view::npos) six.resize(6, '0');
    const auto sec = whole(s), us = whole(six);
    if (!sec || !us) return bad();
    return ((*h * 60 + *m) * 60 + *sec) * 1000000 + *us;
}

// timedelta -> "H:MM:SS.mmm"
std::string format_timestamp(Micros td) {
    const double total = total_seconds(td);
    const auto h = static_cast<long long>(py_floordiv(total, 3600));
    const auto m = static_cast<long long>(py_floordiv(py_mod(total, 3600), 60));
    return std::format("{}:{:02d}:{:06.3f}", h, m, py_mod(total, 60));
}

std::string f2(double value) {
    return std::format("{:.2f}", value);
}

template <class T> std::string join(const std::vector<T> &items, std::string_view between, auto text) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); i++) out += (i ? std::string(between) : std::string()) + text(items[i]);
    return out;
}

// repr() of a list of whole numbers: "[1, 2, 3]".
std::string list_repr(const std::vector<int> &items) {
    return "[" + join(items, ", ", [](int v) { return std::to_string(v); }) + "]";
}

std::string lines(const std::vector<std::string> &log) {
    return join(log, "\n", [](const std::string &l) { return l; });
}

const XmlElement *child(const XmlElement &parent, std::string_view name, bool spaced) {
    return parent.find(spaced ? std::format("{{urn:matroskachapters}}{}", name) : std::string(name));
}

// atom.find('ChapterDisplay/ChapterString'): the first ChapterString of any ChapterDisplay
const XmlElement *chapter_string(const XmlElement &atom, bool spaced) {
    const std::string display = spaced ? "{urn:matroskachapters}ChapterDisplay" : "ChapterDisplay";
    for (const XmlElement *d : atom.findall(display))
        if (const XmlElement *s = child(*d, "ChapterString", spaced)) return s;
    return nullptr;
}

std::vector<Chapter> chapters_from(std::string_view xml) {
    std::vector<Chapter> chapters;
    if (py::is_blank(xml)) return chapters;
    const auto root = parse_xml(xml);
    if (!root) return chapters; // a file without chapters can leave nothing usable behind: not a failure
    std::vector<const XmlElement *> atoms = root->iter("{urn:matroskachapters}ChapterAtom");
    std::erase(atoms, &*root);
    if (atoms.empty()) {
        atoms = root->iter("ChapterAtom");
        std::erase(atoms, &*root);
    }
    for (const XmlElement *atom : atoms) {
        const XmlElement *start = child(*atom, "ChapterTimeStart", true);
        if (!start) start = child(*atom, "ChapterTimeStart", false);
        const XmlElement *title = chapter_string(*atom, true);
        if (!title) title = chapter_string(*atom, false);
        if (start) chapters.push_back({start->text, title ? title->text : std::string()});
    }
    return chapters;
}

struct Ran {
    ExitStatus status;
    std::string out, err;
};
// Runs a program and keeps what it printed; nothing when it is not installed.
std::optional<Ran> run(const std::vector<std::string> &argv, const std::atomic<bool> *cancel) {
    if (find_program(argv[0]).empty()) return std::nullopt;
    Ran ran;
    ProcessOptions options;
    options.on_stdout_bytes = [&](std::string_view bytes) { ran.out += bytes; };
    options.on_stderr_line = [&](std::string_view line) { ran.err += std::string(line) + "\n"; };
    options.cancel = cancel;
    const auto status = run_process(argv, options);
    if (!status) return std::nullopt;
    ran.status = *status;
    return ran;
}

std::string not_found(std::string_view tool) {
    return std::format("Error: '{}' not found. Is mkvtoolnix installed and in your system's PATH?", tool);
}

} // namespace

std::span<const std::string_view> modes() {
    return kModes;
}

std::string_view split_kind_for_mode(std::string_view mode) {
    return mode == kManualTimestamps ? "timestamps" : "chapters";
}

Result<MkvInfo> info_from(std::string_view mkvmerge_json, std::string_view chapters_xml) {
    json data;
    try {
        data = json::parse(mkvmerge_json);
    } catch (const json::exception &) {
        return stop(std::format("Error: Could not parse JSON output from mkvmerge.\nRaw output: {}", mkvmerge_json));
    }
    MkvInfo info;
    const auto object = [](const json &in, const char *key) {
        const auto found = in.is_object() ? in.find(key) : in.end();
        return in.is_object() && found != in.end() && found->is_object() ? *found : json::object();
    };
    const json props = object(object(data, "container"), "properties");
    if (const auto d = props.find("duration"); d != props.end() && d->is_number_integer())
        info.duration_ns = d->get<std::int64_t>();
    if (const auto tracks = data.find("tracks"); data.is_object() && tracks != data.end() && tracks->is_array())
        for (const json &t : *tracks) {
            if (!t.is_object()) continue;
            TrackInfo track;
            const auto text = [](const json &in, const char *key, std::string &into) {
                if (const auto f = in.find(key); f != in.end() && f->is_string()) into = f->get<std::string>();
            };
            if (const auto id = t.find("id"); id != t.end() && id->is_number_integer())
                track.id = id->get<std::int64_t>();
            text(t, "type", track.type);
            text(t, "codec", track.codec);
            text(object(t, "properties"), "language", track.language);
            info.tracks.push_back(std::move(track));
        }
    info.chapters = chapters_from(chapters_xml);
    return info;
}

Result<MkvInfo> get_mkv_info(const std::string &path, const std::atomic<bool> *cancel) {
    const auto merged = run({"mkvmerge", "-J", path}, cancel);
    if (!merged) return stop(not_found("mkvmerge"));
    if (!merged->status.ok())
        return stop(std::format("Error executing command: mkvmerge -J {}\nmkvmerge stderr: {}", path, merged->err));
    // The chapters as XML on mkvextract's standard output: nothing is written
    // to disk for them. A file without chapters gives nothing, and a
    // mkvextract that fails means the same.
    std::string xml;
    if (const auto extracted = run({"mkvextract", path, "chapters"}, cancel); extracted && extracted->status.ok())
        xml = extracted->out;
    return info_from(merged->out, xml);
}

Result<std::vector<ChapterRow>> build_chapter_rows(const MkvInfo &info) {
    const Micros container = micros_from(static_cast<double>(info.duration_ns) / 1000);
    std::vector<ChapterRow> rows;
    for (std::size_t i = 0; i < info.chapters.size(); i++) {
        const Chapter &chapter = info.chapters[i];
        if (chapter.time_start.empty()) continue;
        const auto start = parse_time(chapter.time_start);
        if (!start) return std::unexpected(start.error());
        Micros end = container;
        if (i + 1 < info.chapters.size() && !info.chapters[i + 1].time_start.empty()) {
            const auto next = parse_time(info.chapters[i + 1].time_start);
            if (!next) return std::unexpected(next.error());
            end = *next;
        }
        rows.push_back({static_cast<int>(i + 1), total_seconds(*start) / 60, total_seconds(end - *start) / 60,
                        chapter.title, format_timestamp(*start)});
    }
    return rows;
}

Result<std::pair<std::string, double>> normalize_timestamp(std::string_view given) {
    const std::string token = py::strip(given);
    if (token.empty()) return stop("empty timestamp");

    // ^(?:(\d+):)?(\d{1,2}):(\d{1,2})(?:\.(\d{1,9}))?$
    const auto parts = split_on(token, ':');
    if (parts.size() == 2 || parts.size() == 3) {
        const bool three = parts.size() == 3;
        std::string_view sec_part = parts.back(), frac_part;
        bool has_frac = false;
        if (const std::size_t dot = sec_part.find('.'); dot != std::string_view::npos) {
            has_frac = true;
            frac_part = sec_part.substr(dot + 1);
            sec_part = sec_part.substr(0, dot);
        }
        const std::string_view min_part = parts[parts.size() - 2];
        const auto two_digits = [](std::string_view t) { return all_digits(t) && t.size() <= 2; };
        const auto hours_in = three ? whole(parts[0]) : std::optional<std::int64_t>(0);
        if (two_digits(min_part) && two_digits(sec_part) &&
            (!has_frac || (all_digits(frac_part) && frac_part.size() <= 9)) && (!three || all_digits(parts[0]))) {
            if (!hours_in) return stop(std::format("'{}' is not a timestamp. {}", token, kTimestampHelp));
            std::int64_t hours = *hours_in, minutes = *whole(min_part);
            const std::int64_t seconds = *whole(sec_part);
            std::string frac(frac_part);
            frac.resize(9, '0');
            if (seconds > 59) return stop(std::format("'{}' has a seconds field above 59", token));
            if (!three) {
                // two fields are mm:ss, and the minutes may pass 59 ("95:00" is 1 h 35 min)
                hours = minutes / 60;
                minutes = minutes % 60;
            } else if (minutes > 59) {
                return stop(std::format("'{}' has a minutes field above 59", token));
            }
            const double total =
                static_cast<double>(hours * 3600 + minutes * 60 + seconds) + static_cast<double>(*whole(frac)) / 1e9;
            return std::pair(std::format("{:02d}:{:02d}:{:02d}.{}", hours, minutes, seconds, frac), total);
        }
    }

    // ^(\d+(?:\.\d+)?)(s|ms|us)$, in either case
    const std::string lower = py::lower_ascii(token);
    double factor = 0;
    std::string_view number = lower;
    if (number.ends_with("ms")) {
        factor = 1e-3;
        number.remove_suffix(2);
    } else if (number.ends_with("us")) {
        factor = 1e-6;
        number.remove_suffix(2);
    } else if (number.ends_with("s")) {
        factor = 1.0;
        number.remove_suffix(1);
    }
    const std::size_t dot = number.find('.');
    const bool shaped = dot == std::string_view::npos
                            ? all_digits(number)
                            : all_digits(number.substr(0, dot)) && all_digits(number.substr(dot + 1));
    const auto value = factor != 0 && shaped ? py::to_float(number) : std::nullopt;
    if (!value) return stop(std::format("'{}' is not a timestamp. {}", token, kTimestampHelp));
    const double total = *value * factor;

    const auto hours = static_cast<long long>(py_floordiv(total, 3600));
    const auto minutes = static_cast<long long>(py_floordiv(py_mod(total, 3600), 60));
    const auto seconds = static_cast<long long>(py_mod(total, 60));
    const long long nanos = py::round_half_even((total - std::trunc(total)) * 1e9);
    return std::pair(std::format("{:02d}:{:02d}:{:02d}.{:09d}", hours, minutes, seconds, nanos), total);
}

Result<TimestampList> parse_timestamp_list(std::string_view text) {
    struct Parsed {
        double seconds;
        std::string canonical, raw;
    };
    std::vector<Parsed> parsed;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find_first_of(",\n;", start);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view token = text.substr(start, end - start);
        start = end + 1;
        if (py::is_blank(token)) continue;
        auto one = normalize_timestamp(token);
        if (!one) return std::unexpected(one.error());
        parsed.push_back({one->second, one->first, py::strip(token)});
    }
    if (parsed.empty()) return stop(std::format("No timestamps given. {}", kTimestampHelp));

    TimestampList out;
    std::vector<Parsed> ordered = parsed;
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const Parsed &a, const Parsed &b) { return a.seconds < b.seconds; });
    for (std::size_t i = 0; i < parsed.size(); i++)
        if (ordered[i].raw != parsed[i].raw) {
            out.warnings.emplace_back("Timestamps were not in ascending order and have been sorted - mkvmerge consumes "
                                      "them in order, so an out-of-order entry would never be reached.");
            break;
        }
    std::set<std::string> seen;
    for (const Parsed &p : ordered) {
        if (!seen.insert(p.canonical).second) {
            out.warnings.push_back(std::format("Duplicate timestamp {} ignored.", p.raw));
            continue;
        }
        out.stamps.push_back(p.canonical);
        out.seconds.push_back(p.seconds);
    }
    return out;
}

namespace {

Result<Analysis> analyze_manual_timestamps(const MkvInfo &info, const std::string &manual) {
    std::vector<std::string> log = {"--- After Timestamps (Manual) ---"};
    const double total_min = info.duration_ns ? (static_cast<double>(info.duration_ns) / 1e9) / 60 : 0.0;
    if (total_min != 0)
        log.push_back(std::format("  File duration: {} min ({})", f2(total_min),
                                  format_timestamp(micros_from_seconds(static_cast<double>(info.duration_ns) / 1e9))));

    const auto rows = build_chapter_rows(info);
    if (!rows) return std::unexpected(rows.error());
    if (!rows->empty()) {
        log.emplace_back("\n  Chapter starts, for reference (double-click one to use it):");
        for (const ChapterRow &row : *rows)
            log.push_back(std::format("    Chapter {:<3} | Start {}{}", row.num, row.start_str,
                                      row.title.empty() ? std::string() : "  " + row.title));
    } else {
        log.emplace_back("  (File has no chapters - that is fine for this mode.)");
    }

    if (py::is_blank(manual)) {
        log.push_back(std::format("\n  Enter one or more timestamps to split after. {}", kTimestampHelp));
        log.emplace_back("  mkvmerge starts a new file once the stream reaches each timestamp,");
        log.emplace_back("  at the next key frame - the same as mkvtoolnix's 'After specific timestamps'.");
        return Analysis{lines(log), {}};
    }

    const auto list = parse_timestamp_list(manual);
    if (!list) {
        log.push_back(std::format("\n❌ {}", list.error().text));
        return Analysis{lines(log), {}};
    }

    log.emplace_back("\n--- Split points ---");
    for (const std::string &warning : list->warnings) log.push_back(std::format("  ⚠️ {}", warning));

    std::vector<double> bounds = {0.0};
    for (const double sec : list->seconds) bounds.push_back(sec / 60);
    if (total_min != 0) bounds.push_back(total_min);
    for (std::size_t i = 0; i < list->stamps.size(); i++) {
        const double sec = list->seconds[i];
        std::string note;
        if (sec <= 0)
            note = "  ⚠️ at 0:00 - produces an empty first file";
        else if (total_min != 0 && sec / 60 >= total_min)
            note = std::format("  ⚠️ at or past the end of the file ({} min) - mkvmerge will not split here",
                               f2(total_min));
        log.push_back(std::format("  Split {}: {}  ({} min){}", i + 1, list->stamps[i], f2(sec / 60), note));
    }

    if (total_min != 0) {
        std::vector<double> parts;
        for (std::size_t k = 0; k + 1 < bounds.size(); k++) parts.push_back(bounds[k + 1] - bounds[k]);
        log.push_back("\n  \U0001F4CA Resulting part durations: " + join(parts, ", ", f2) + " min");
    }

    log.emplace_back("\n--- Final Step: Finalizing Split Points ---");
    log.push_back(std::format("Final split points (timestamps to split AFTER): {}",
                              join(list->stamps, ", ", [](const std::string &s) { return s; })));
    log.push_back(std::format("\n✅ Total Parts: {}", list->stamps.size() + 1));
    return Analysis{lines(log), list->stamps};
}

bool fuzzy_pattern_match(std::string_view a, std::string_view b, int allowed) {
    if (a.size() != b.size()) return false;
    int mismatches = 0;
    for (std::size_t i = 0; i < a.size(); i++) mismatches += a[i] != b[i];
    return mismatches <= allowed;
}

} // namespace

Result<Analysis> analyze_chapters(const MkvInfo &info, const Params &params) {
    const std::string_view mode = params.mode;
    if (mode == kManualTimestamps) return analyze_manual_timestamps(info, params.manual_timestamps);

    if (info.chapters.empty()) return Analysis{"❌ No chapters found in this file.", {}};
    if (info.duration_ns == 0) return Analysis{"❌ Could not determine container duration.", {}};

    const Micros container = micros_from(static_cast<double>(info.duration_ns) / 1000);
    std::vector<std::string> log = {"--- Step 1: Chapter Analysis ---"};
    std::vector<int> split_points;
    const auto built = build_chapter_rows(info);
    if (!built) return std::unexpected(built.error());
    const std::vector<ChapterRow> &rows = *built;
    for (const ChapterRow &row : rows)
        log.push_back(std::format("  Chapter {:<3} | Duration: {} minutes{}", row.num, f2(row.duration_min),
                                  row.title.empty() ? std::string() : " (" + row.title + ")"));

    const double min_duration = params.min_duration;
    // Python prints the float as repr gives it ("15.0")
    const std::string min_text = py::repr_float(min_duration);
    const int num_episodes = params.num_episodes;

    // The chapters longer than the minimum: what three of the modes start from.
    std::vector<int> main_nums;
    const auto find_main = [&]() -> bool {
        log.push_back(std::format("\n--- Step 2: Finding Main Content (Min Duration > {} min) ---", min_text));
        for (const ChapterRow &row : rows)
            if (row.duration_min > min_duration) main_nums.push_back(row.num);
        if (main_nums.empty()) {
            log.push_back(std::format("❌ No chapters found longer than {} minutes.", min_text));
            return false;
        }
        std::sort(main_nums.begin(), main_nums.end());
        main_nums.erase(std::unique(main_nums.begin(), main_nums.end()), main_nums.end());
        log.push_back("Found potential main content chapters: " +
                      join(main_nums, ", ", [](int n) { return std::to_string(n); }));
        return true;
    };
    const auto is_main = [&](int num) { return std::binary_search(main_nums.begin(), main_nums.end(), num); };

    if (mode == kTimeBased) {
        const double target = params.target_duration;
        if (!(target > 0)) return stop("float division by zero");
        log.emplace_back("\n--- Step 2 (Time-based): Snapping to Chapter Boundaries ---");
        const double total_min = total_seconds(container) / 60;
        log.push_back(
            std::format("  Total duration: {} min | Target episode length: {} min", f2(total_min), f2(target)));
        log.push_back(std::format("  Estimated episodes: {}", f2(total_min / target)));

        // Each episode should end as near (previous split + target) as a real
        // chapter start allows. The last episode takes whatever short tail is
        // left (extra credits, previews), so it may run longer than the target.
        const double min_episode = target * 0.5;

        // First guess: the disc holds N episodes of exactly equal length
        // (common on Blu-rays). When every k * (total / N) lands on a chapter
        // start almost exactly, those are the boundaries.
        std::vector<const ChapterRow *> equal_fit;
        const std::int64_t n_eps = py::round_half_even(total_min / target);
        double anchor = 0;
        if (n_eps >= 2) {
            anchor = total_min / static_cast<double>(n_eps);
            const double fit_tol = 0.05;
            std::vector<const ChapterRow *> picks;
            bool given_up = false;
            for (std::int64_t k = 1; k < n_eps; k++) {
                if (rows.size() < 2) return stop("min() iterable argument is empty");
                const double want = static_cast<double>(k) * anchor;
                const ChapterRow *near = &rows[1];
                for (std::size_t i = 2; i < rows.size(); i++)
                    if (std::fabs(rows[i].start_min - want) < std::fabs(near->start_min - want)) near = &rows[i];
                if (std::fabs(near->start_min - want) > fit_tol) {
                    log.push_back(std::format("  Equal-division check: no boundary within {} min of {} min (closest: "
                                              "Chapter {} at {}) — disc is not evenly authored.",
                                              f2(fit_tol), f2(want), near->num, f2(near->start_min)));
                    given_up = true;
                    break;
                }
                picks.push_back(near);
            }
            std::set<int> distinct;
            for (const ChapterRow *p : picks) distinct.insert(p->num);
            if (!given_up && !picks.empty() && distinct.size() == picks.size()) equal_fit = picks;
        }

        if (!equal_fit.empty()) {
            const auto m = static_cast<long long>(anchor);
            const double s = (anchor - static_cast<double>(m)) * 60;
            log.push_back(std::format("  ✅ Disc divides evenly into {} episodes of {} min ({}:{:04.1f}) — every "
                                      "boundary matches exactly. Using equal-parts splits.",
                                      n_eps, f2(anchor), m, s));
            for (std::size_t k = 1; k <= equal_fit.size(); k++) {
                const ChapterRow &ch = *equal_fit[k - 1];
                log.push_back(std::format("  Split {}: Chapter {} start at {} min ({:+.3f} min from exact).", k, ch.num,
                                          f2(ch.start_min), ch.start_min - static_cast<double>(k) * anchor));
                split_points.push_back(ch.num);
            }
        }

        double prev_split_min = 0.0;
        int prev_num = 1;
        while (equal_fit.empty()) {
            const double ideal = prev_split_min + target;
            // chapter starts after the previous split that would not make an episode too short
            std::vector<const ChapterRow *> candidates;
            for (const ChapterRow &ch : rows)
                if (ch.num > prev_num && ch.start_min >= prev_split_min + min_episode) candidates.push_back(&ch);
            if (candidates.empty()) break;

            // The nearest chapter start, and nothing cleverer: what a chapter
            // means differs too much between discs. A near-tie is said in the log.
            const auto nearest = [&](const ChapterRow *skip) {
                const ChapterRow *found = nullptr;
                for (const ChapterRow *ch : candidates) {
                    if (skip && ch->num == skip->num) continue;
                    if (!found || std::fabs(ch->start_min - ideal) < std::fabs(found->start_min - ideal)) found = ch;
                }
                return found;
            };
            const ChapterRow *best = nearest(nullptr);
            if (const ChapterRow *runner = nearest(best))
                if (std::fabs(runner->start_min - ideal) - std::fabs(best->start_min - ideal) < 0.5)
                    log.push_back(std::format("  ⚠️ Near-tie: Chapter {} at {} min was almost as close as Chapter {} "
                                              "— worth double-checking this split.",
                                              runner->num, f2(runner->start_min), best->num));

            const double remaining = total_min - best->start_min;
            if (remaining < min_episode) {
                log.push_back(std::format("  Remaining {} min after Chapter {} is under {} min — keeping it with the "
                                          "last episode.",
                                          f2(remaining), best->num, f2(min_episode)));
                break;
            }
            log.push_back(
                std::format("  Split {}: ideal at {} min → snapped to Chapter {} start ({} min, {:+.2f} min off). "
                            "Episode duration: {} min.",
                            split_points.size() + 1, f2(ideal), best->num, f2(best->start_min), best->start_min - ideal,
                            f2(best->start_min - prev_split_min)));
            split_points.push_back(best->num);
            prev_split_min = best->start_min;
            prev_num = best->num;
        }

        if (!split_points.empty()) {
            std::vector<double> bounds = {0.0};
            for (const int sp : split_points)
                for (const ChapterRow &ch : rows)
                    if (ch.num == sp) {
                        bounds.push_back(ch.start_min);
                        break;
                    }
            bounds.push_back(total_min);
            std::vector<double> durations;
            for (std::size_t k = 0; k + 1 < bounds.size(); k++) durations.push_back(bounds[k + 1] - bounds[k]);
            log.push_back("\n  \U0001F4CA Episode durations: " + join(durations, ", ", f2) + " min");
            log.push_back(std::format("     Average: {} min (last episode may run long by design)",
                                      f2(pystats::mean(durations))));
        } else {
            log.emplace_back("  File is not long enough for more than one episode at this target — no splits.");
        }

    } else if (mode == kPattern) {
        if (!find_main()) return Analysis{lines(log), {}};
        log.emplace_back("\n--- Step 3 (Pattern Recognition): Enhanced Pattern Analysis ---");
        std::string signature;
        for (const ChapterRow &ch : rows) signature += is_main(ch.num) ? 'L' : ch.duration_min < 2.5 ? 'S' : 'M';
        log.push_back(std::format("  Generated Signature: {}", signature));
        log.push_back(std::format("  L = Long/Main content (>{} min)", min_text));
        log.push_back(std::format("  M = Medium content (2.5-{} min)", min_text));
        log.emplace_back("  S = Short content (<2.5 min)");

        log.emplace_back("\n--- Step 4 (Pattern Recognition): Finding Repeating Pattern with Fuzzy Matching ---");
        std::string best_pattern;
        double best_coverage = 0;
        const auto length = static_cast<long>(signature.size());
        // longer patterns first, none longer than half the signature
        for (long p_len = std::min(length / 2, 10L); p_len > 0; p_len--) {
            const std::string pattern = signature.substr(0, static_cast<std::size_t>(p_len));
            long exact = 1, fuzzy = 0;
            for (long i = p_len; i < length - p_len + 1; i += p_len) {
                const std::string segment =
                    signature.substr(static_cast<std::size_t>(i), static_cast<std::size_t>(p_len));
                if (segment == pattern) {
                    exact += 1 + fuzzy;
                    fuzzy = 0;
                } else if (fuzzy_pattern_match(pattern, segment, 1)) {
                    fuzzy++;
                    log.push_back(std::format("  ~ Fuzzy match at position {}: '{}' ≈ '{}'", i, segment, pattern));
                } else {
                    break;
                }
            }
            const long consecutive = exact + fuzzy;
            const double coverage = static_cast<double>(consecutive * p_len) / static_cast<double>(length);
            // at least three quarters covered, and the pattern seen at least twice
            if (coverage >= 0.75 && consecutive >= 2) {
                if (coverage > best_coverage ||
                    (coverage >= best_coverage * 0.95 && pattern.size() > best_pattern.size())) {
                    best_pattern = pattern;
                    best_coverage = coverage;
                    log.push_back(std::format(
                        "  Candidate pattern: '{}' (length: {}, consecutive matches: {}, coverage: {:.1f}%)", pattern,
                        best_pattern.size(), consecutive, coverage * 100));
                    if (coverage >= 0.90 && pattern.size() >= 3) break;
                }
            }
        }

        if (!best_pattern.empty()) {
            log.push_back(std::format("  ✅ Found repeating pattern: '{}' (length: {}, coverage: {:.1f}%)",
                                      best_pattern, best_pattern.size(), best_coverage * 100));
            const auto mains = std::count(best_pattern.begin(), best_pattern.end(), 'L');
            if (mains > 1)
                log.push_back(std::format("  ℹ️ Pattern contains {} main content chapters. Treating as a single "
                                          "multi-part episode.",
                                          mains));
            for (std::size_t i = best_pattern.size(); i < signature.size(); i += best_pattern.size())
                split_points.push_back(static_cast<int>(i + 1));
        } else {
            log.emplace_back("  ❌ Could not determine a confident repeating pattern (even with fuzzy matching).");
        }

    } else if (mode == kStatGap) {
        if (!find_main()) return Analysis{lines(log), {}};
        log.emplace_back("\n--- Step 3 (Statistical Gap): Finding Episode Gaps ---");
        struct Gap {
            double duration;
            int end_chapter;
        };
        std::vector<Gap> gaps;
        for (std::size_t i = 0; i + 1 < main_nums.size(); i++) {
            if (main_nums[i + 1] <= main_nums[i] + 1) continue;
            std::vector<double> between;
            for (const ChapterRow &ch : rows)
                if (ch.num >= main_nums[i] + 1 && ch.num <= main_nums[i + 1] - 1) between.push_back(ch.duration_min);
            gaps.push_back({py::sum(between), main_nums[i + 1] - 1});
        }
        for (const Gap &gap : gaps)
            log.push_back(
                std::format("  Gap ending at chapter {}. Duration: {} min.", gap.end_chapter, f2(gap.duration)));

        if (gaps.size() > 1) {
            std::vector<double> durations;
            for (const Gap &gap : gaps) durations.push_back(gap.duration);
            const double mean = pystats::mean(durations), stdev = pystats::stdev(durations);
            const double threshold = mean + (1.5 * stdev);
            log.push_back(std::format("\n  Gap stats: Avg={}, StdDev={}", f2(mean), f2(stdev)));
            log.push_back(std::format("  Identifying splits as gaps > threshold of {} min.", f2(threshold)));
            for (const Gap &gap : gaps)
                if (gap.duration > threshold) split_points.push_back(gap.end_chapter + 1);
        } else if (gaps.size() == 1) {
            log.emplace_back("  Only one gap found, assuming it's the split point.");
            split_points.push_back(gaps[0].end_chapter + 1);
        }

    } else if (mode == kShortest) {
        if (!find_main()) return Analysis{lines(log), {}};
        log.emplace_back("\n--- Step 3 (Shortest Chapter): Grouping and Finding Splits ---");
        std::vector<std::vector<int>> groups = {{main_nums[0]}};
        for (std::size_t i = 1; i < main_nums.size(); i++) {
            if (main_nums[i] != main_nums[i - 1] + 1) groups.emplace_back();
            groups.back().push_back(main_nums[i]);
        }
        log.push_back("Detected main content groups: [" + join(groups, ", ", list_repr) + "]");

        if (groups.size() > 1) {
            for (std::size_t i = 0; i + 1 < groups.size(); i++) {
                const ChapterRow *shortest = nullptr;
                for (const ChapterRow &ch : rows)
                    if (ch.num > groups[i].back() && ch.num < groups[i + 1].front() &&
                        (!shortest || ch.duration_min < shortest->duration_min))
                        shortest = &ch;
                if (!shortest) continue;
                log.push_back(
                    std::format("  Shortest chapter in gap is Chapter {} ({} min). Splitting before Chapter {}.",
                                shortest->num, f2(shortest->duration_min), shortest->num + 1));
                split_points.push_back(shortest->num + 1);
            }
        } else {
            log.emplace_back(
                "  Only one main content group found — nothing to split. If this file should contain multiple "
                "episodes, try lowering 'Min Content Duration' (episodes chaptered as Part A/Part B may have no "
                "single chapter above the threshold).");
        }

    } else if (mode == kRemoveFromEnd) {
        const int to_remove = num_episodes; // the same parameter, used for this
        const auto total = static_cast<int>(rows.size());
        log.push_back(std::format("\n--- Step 2 (Remove from End): Removing last {} chapter(s) ---", to_remove));
        log.push_back(std::format("  Total chapters: {}", total));
        if (to_remove >= total) {
            log.push_back(
                std::format("❌ Cannot remove {} chapters from a file with only {} chapters.", to_remove, total));
            return Analysis{lines(log), {}};
        }
        const int split_before = total - to_remove + 1;
        log.push_back(
            std::format("  Splitting before chapter {} to keep chapters 1-{}", split_before, split_before - 1));
        split_points.push_back(split_before);

    } else if (mode == kManualChapters) {
        log.emplace_back("\n--- Step 2 (Before Chapters): Chapter starts ---");
        log.emplace_back("  Tick chapters in the Chapters table to split before them, then Generate Command.");
        log.emplace_back("  Same as mkvtoolnix's 'Before chapters' mode: mkvmerge splits at the first");
        log.emplace_back("  key frame at or after the chapter's start time.");
        std::set<int> valid;
        for (const ChapterRow &row : rows) {
            log.push_back(std::format("  Chapter {:<3} | Start {} | {} min{}{}", row.num, row.start_str,
                                      f2(row.duration_min), row.title.empty() ? std::string() : "  " + row.title,
                                      row.start_min <= 0 ? "   (starts at 0:00 - mkvmerge never splits here)" : ""));
            if (row.start_min > 0) valid.insert(row.num);
        }
        for (const int num : std::set<int>(params.manual_chapters.begin(), params.manual_chapters.end())) {
            if (valid.contains(num))
                split_points.push_back(num);
            else
                log.push_back(std::format("  ⚠️ Chapter {} cannot be a split point - skipped.", num));
        }

    } else if (mode == kEpisodeCount) {
        if (!find_main()) return Analysis{lines(log), {}};
        log.push_back(std::format("\n--- Step 3 (Manual): Clustering into {} Episodes ---", num_episodes));
        struct Gap {
            int size;
            int start_chapter;
        };
        std::vector<Gap> gaps;
        for (std::size_t i = 0; i + 1 < main_nums.size(); i++)
            if (main_nums[i + 1] - main_nums[i] > 1)
                gaps.push_back({main_nums[i + 1] - main_nums[i], main_nums[i + 1]});
        if (static_cast<long>(gaps.size()) < num_episodes - 1) {
            log.push_back(std::format("⚠️ Warning: Found {} gaps, but expected {}.", gaps.size(), num_episodes - 1));
            for (const Gap &gap : gaps) split_points.push_back(gap.start_chapter);
        } else {
            // the largest gaps; among equals, the earlier first
            std::stable_sort(gaps.begin(), gaps.end(), [](const Gap &a, const Gap &b) { return a.size > b.size; });
            const auto take = static_cast<std::size_t>(std::max(num_episodes - 1, 0));
            for (std::size_t i = 0; i < std::min(take, gaps.size()); i++) split_points.push_back(gaps[i].start_chapter);
            std::sort(split_points.begin(), split_points.end());
        }
    }

    log.emplace_back("\n--- Final Step: Finalizing Split Points ---");
    log.push_back(std::format("Final split points (chapter numbers to split BEFORE): {}",
                              split_points.empty() ? std::string("None") : list_repr(split_points)));
    log.push_back(std::format("\n✅ Total Episodes Found: {}", split_points.size() + 1));

    Analysis out{lines(log), {}};
    for (const int sp : split_points) out.split_points.push_back(std::to_string(sp));
    return out;
}

std::string generate_mkvmerge_command(const std::string &input_path, const std::vector<std::string> &split_points,
                                      const std::vector<TrackMod> &track_mods, std::string_view split_kind) {
    if (input_path.empty()) return {};
    const std::string base = py::splitext(py::basename(input_path)).first;
    // mkvmerge puts -001, -002 and on after the name; "-split" keeps the parts apart from the source
    const std::string output = py::join(py::dirname(input_path), base + "-split.mkv");

    std::vector<std::string> parts = {"mkvmerge", "-o", std::format("\"{}\"", output)};
    for (const TrackMod &mod : track_mods)
        if (!mod.language.empty()) parts.push_back(std::format("--language {}:\"{}\"", mod.tid, mod.language));
    if (!split_points.empty())
        parts.push_back(std::format("--split {}:{}", split_kind == "timestamps" ? "timestamps" : "chapters",
                                    join(split_points, ",", [](const std::string &s) { return s; })));
    parts.push_back(std::format("\"{}\"", input_path));
    return join(parts, " ", [](const std::string &s) { return s; });
}

Result<std::vector<std::string>> shlex_split(std::string_view text) {
    // shlex.shlex(text, posix=True) with whitespace_split on and no comments
    std::vector<std::string> words;
    std::string word;
    bool in_word = false;
    char quote = 0;
    for (std::size_t i = 0; i < text.size(); i++) {
        const char c = text[i];
        if (quote == '\'') {
            if (c == '\'')
                quote = 0;
            else
                word += c;
        } else if (quote == '"') {
            if (c == '"') {
                quote = 0;
            } else if (c == '\\') {
                if (i + 1 >= text.size()) return stop("No escaped character");
                const char next = text[++i];
                if (next != '"' && next != '\\') word += '\\'; // only those two are escaped inside double quotes
                word += next;
            } else {
                word += c;
            }
        } else if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (in_word) words.push_back(std::move(word));
            word.clear();
            in_word = false;
        } else if (c == '\'' || c == '"') {
            quote = c;
            in_word = true;
        } else if (c == '\\') {
            if (i + 1 >= text.size()) return stop("No escaped character");
            word += text[++i];
            in_word = true;
        } else {
            word += c;
            in_word = true;
        }
    }
    if (quote) return stop("No closing quotation");
    if (in_word) words.push_back(std::move(word));
    return words;
}

Result<double> parse_target_duration(std::string_view given) {
    const std::string text = py::strip(given);
    if (text.empty()) return stop("Target episode duration is empty. Use mm:ss, e.g. 23:40.");
    const auto invalid = [&] {
        return stop(std::format("Invalid target duration '{}'. Use mm:ss, e.g. 23:40.", text));
    };
    // int() and float() also take a sign and spaces around the number
    const auto py_int = [](std::string_view part) -> std::optional<double> {
        const auto value = py::to_float(part);
        const std::string bare = py::strip(part);
        std::string_view digits = bare;
        if (!digits.empty() && (digits.front() == '+' || digits.front() == '-')) digits.remove_prefix(1);
        std::string plain(digits);
        std::erase(plain, '_');
        if (!value || !all_digits(plain)) return std::nullopt;
        return value;
    };
    double minutes = 0;
    if (const std::size_t colon = text.find(':'); colon != std::string::npos) {
        const auto m = py_int(std::string_view(text).substr(0, colon)),
                   s = py_int(std::string_view(text).substr(colon + 1));
        if (!m || !s) return invalid();
        minutes = *m + *s / 60.0;
    } else {
        const auto value = py::to_float(text);
        if (!value) return invalid();
        minutes = *value;
    }
    if (!(minutes > 0) && !std::isnan(minutes)) return stop("Target episode duration must be greater than zero.");
    return minutes;
}

std::string format_target_duration(double minutes) {
    auto m = static_cast<long long>(minutes);
    long long s = py::round_half_even((minutes - static_cast<double>(m)) * 60);
    if (s == 60) {
        m += 1;
        s = 0;
    }
    return std::format("{}:{:02d}", m, s);
}

std::string drop_notes(const std::vector<std::string> &paths, std::string_view mode) {
    if (paths.empty()) return {};
    const std::string &path = paths[0];
    const std::string name = py::basename(path);
    std::vector<std::string> notes;
    if (paths.size() > 1) notes.push_back(std::format("{} items dropped - using the first: {}", paths.size(), name));
    const bool is_dir = py::isdir(path);
    if (is_dir && mode != kRemoveFromEnd)
        notes.emplace_back("This is a folder. Folder input only works in 'Remove Chapters from End' mode.");
    else if (!is_dir && !py::lower_for_compare(path).ends_with(".mkv"))
        notes.push_back(std::format("'{}' is not an .mkv - analysis will probably fail.", name));
    if (notes.empty())
        notes.push_back(std::format("Loaded {}: {}", is_dir ? "folder" : "file", name.empty() ? path : name));
    return lines(notes);
}

std::vector<std::string> mkv_files_in(const std::string &folder) {
    const py::Listing listing = py::listdir_walk(folder);
    std::vector<std::string> names = listing.files;
    names.insert(names.end(), listing.dirs.begin(), listing.dirs.end()); // os.listdir does not tell them apart
    std::vector<std::string> out;
    for (const std::string &name : names)
        if (py::lower_for_compare(name).ends_with(".mkv")) out.push_back(py::join(folder, name));
    std::sort(out.begin(), out.end());
    return out;
}

Result<std::optional<int>> run_command_line(const std::string &command, const Line &line,
                                            const std::atomic<bool> *cancel) {
    const auto argv = shlex_split(command);
    if (!argv) return std::unexpected(argv.error());
    if (argv->empty()) return stop("list index out of range");
    if (find_program((*argv)[0]).empty())
        return stop(std::format("[Errno 2] No such file or directory: {}", py::repr_str((*argv)[0])));

    // lines as Python's text mode reads them: "\n", "\r" and "\r\n" each end one
    std::string pending;
    bool after_cr = false;
    const auto emit = [&] {
        if (line) line(py::strip(py::decode_utf8_replace(pending)));
        pending.clear();
    };
    ProcessOptions options;
    options.merge_stderr = true;
    options.cancel = cancel;
    options.kill_grace_ms = 0; // the Python tool kills, it does not ask
    options.on_stdout_bytes = [&](std::string_view bytes) {
        for (const char c : bytes) {
            if (c == '\n' && after_cr) {
                after_cr = false; // the second half of "\r\n"
                continue;
            }
            after_cr = c == '\r';
            if (c == '\n' || c == '\r')
                emit();
            else
                pending += c;
        }
    };
    const auto status = run_process(*argv, options);
    if (!status) return std::unexpected(status.error());
    if (status->cancelled || (cancel && cancel->load())) return std::optional<int>();
    if (!pending.empty()) emit();
    return std::optional<int>(status->exited ? status->code : -status->signal);
}

Result<BatchPlan> analyze_batch(const std::vector<std::string> &files, int chapters_to_remove,
                                const std::atomic<bool> *cancel) {
    BatchPlan plan;
    std::vector<std::string> log;
    for (const std::string &file : files) {
        if (cancel && cancel->load()) break;
        log.push_back(std::format("--- Analyzing: {} ---", py::basename(file)));
        const auto info = get_mkv_info(file, cancel);
        if (!info) {
            log.push_back(std::format("  ❌ Error: {}", info.error().text));
            continue;
        }
        Params params;
        params.mode = kRemoveFromEnd;
        params.min_duration = 15.0;
        params.num_episodes = chapters_to_remove;
        params.target_duration = 23.0;
        const auto analysis = analyze_chapters(*info, params);
        if (!analysis) return std::unexpected(analysis.error());
        log.push_back(analysis->log);
        if (!analysis->split_points.empty()) {
            plan.commands.emplace_back(file, generate_mkvmerge_command(file, analysis->split_points, {}));
            log.emplace_back("  ✅ Command generated");
        } else {
            log.emplace_back("  ⚠️ No split points generated");
        }
        log.emplace_back("");
    }
    log.push_back(std::format("\n--- BATCH SUMMARY: {}/{} files ready ---", plan.commands.size(), files.size()));
    plan.log = lines(log);
    return plan;
}

std::optional<int> run_batch(const std::vector<std::pair<std::string, std::string>> &commands, const Line &line,
                             const std::atomic<bool> *cancel) {
    const auto say = [&](const std::string &text) {
        if (line) line(text);
    };
    const std::size_t total = commands.size();
    std::size_t failed = 0;
    for (std::size_t i = 0; i < total; i++) {
        if (cancel && cancel->load()) return std::nullopt;
        say(std::format("\n--- [{}/{}] Processing: {} ---", i + 1, total, py::basename(commands[i].first)));
        say(std::format("Command: {}\n", commands[i].second));
        const auto ran = run_command_line(commands[i].second, line, cancel);
        if (!ran) {
            say(std::format("  FATAL ERROR: {}", ran.error().text));
            failed++;
        } else if (!*ran) {
            return std::nullopt; // cancelled
        } else if (**ran != 0) {
            failed++;
            say(std::format("  ⚠️ Exit code: {}", **ran));
        } else {
            say("  ✅ Done");
        }
    }
    say(std::format("\n--- BATCH COMPLETE: {}/{} succeeded ---", total - failed, total));
    return failed == 0 ? 0 : 1;
}

} // namespace rtk::mkv_splitter
