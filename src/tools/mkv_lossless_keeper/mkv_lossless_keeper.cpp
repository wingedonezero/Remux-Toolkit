#include "tools/mkv_lossless_keeper/mkv_lossless_keeper.h"

#include <array>
#include <charconv>
#include <cstdio>
#include <format>

#include <json.hpp>

#include "base/process.h"
#include "base/pyos.h"
#include "base/pytext.h"

namespace rtk::mkv_lossless_keeper {

namespace {

using nlohmann::json;

constexpr const char *kMkvmerge = "mkvmerge";

constexpr std::array<Category, 8> kAudio = {{
    {"dts_core", "DTS (core / plain DTS)", true},
    {"dts_hra", "DTS-HD High Resolution / DTS Express", true},
    {"ac3", "AC-3 (Dolby Digital)", true},
    {"eac3", "E-AC-3 (Dolby Digital Plus)", true},
    {"aac", "AAC", true},
    {"mp3", "MP3 / MP2", true},
    {"opus", "Opus", false},
    {"vorbis", "Vorbis", false},
}};
constexpr std::array<Category, 4> kSubs = {{
    {"srt", "SRT (SubRip)", false},
    {"ass", "SSA / ASS", false},
    {"pgs", "PGS (Blu-ray bitmap)", false},
    {"vobsub", "VobSub (DVD bitmap)", false},
}};

// So "en", "eng" and "english" all match the same tracks.
constexpr std::array<std::array<std::string_view, 4>, 28> kLangGroups = {{
    {"en", "eng", "english"},         {"ja", "jpn", "japanese"},      {"es", "spa", "spanish"},
    {"fr", "fre", "fra", "french"},   {"de", "ger", "deu", "german"}, {"it", "ita", "italian"},
    {"pt", "por", "portuguese"},      {"ru", "rus", "russian"},       {"zh", "chi", "zho", "chinese"},
    {"ko", "kor", "korean"},          {"ar", "ara", "arabic"},        {"hi", "hin", "hindi"},
    {"nl", "dut", "nld", "dutch"},    {"pl", "pol", "polish"},        {"sv", "swe", "swedish"},
    {"no", "nor", "norwegian"},       {"da", "dan", "danish"},        {"fi", "fin", "finnish"},
    {"cs", "cze", "ces", "czech"},    {"hu", "hun", "hungarian"},     {"th", "tha", "thai"},
    {"tr", "tur", "turkish"},         {"el", "gre", "ell", "greek"},  {"he", "heb", "hebrew"},
    {"uk", "ukr", "ukrainian"},       {"vi", "vie", "vietnamese"},    {"id", "ind", "indonesian"},
    {"ro", "rum", "ron", "romanian"},
}};

bool has(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

// codec_id.upper(), good for comparing with the ASCII ids: the ASCII letters,
// and the three other characters whose upper case is ASCII letters.
std::string upper_for_compare(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); i++) {
        const std::string_view rest = text.substr(i);
        if (rest.starts_with("\xC4\xB1")) { // dotless i
            out += 'I';
            i++;
        } else if (rest.starts_with("\xC5\xBF")) { // long s
            out += 'S';
            i++;
        } else if (rest.starts_with("\xC3\x9F")) { // sharp s
            out += "SS";
            i++;
        } else {
            const char c = text[i];
            out += c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        }
    }
    return out;
}

std::set<std::string> expand_langs(const auto &codes) {
    std::set<std::string> out;
    for (const std::string &code : codes) {
        bool grouped = false;
        for (const auto &group : kLangGroups) {
            bool in_group = false;
            for (const std::string_view name : group) in_group = in_group || (!name.empty() && name == code);
            if (!in_group) continue;
            for (const std::string_view name : group)
                if (!name.empty()) out.emplace(name);
            grouped = true;
        }
        if (!grouped) out.insert(code);
    }
    return out;
}

// Whether the language filter keeps the track. want: the expanded list; empty = no filter.
bool lang_keep(const Track &track, const std::set<std::string> &want, bool keep_und) {
    if (want.empty()) return true;
    std::set<std::string> langs;
    const std::string tl = py::lower(track.language);
    if (!tl.empty() && tl != "und") langs.insert(tl);
    const std::string ietf = py::lower(track.lang_ietf);
    if (!ietf.empty() && ietf != "und") {
        langs.insert(ietf);
        langs.insert(ietf.substr(0, ietf.find('-')));
    }
    if (langs.empty()) return keep_und; // no language named
    for (const std::string &lang : expand_langs(langs))
        if (want.contains(lang)) return true;
    return false;
}

std::string text_of(const json &object, const char *key, std::string_view otherwise) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string(otherwise);
}

std::string join(const std::vector<std::string> &parts, std::string_view between) {
    std::string out;
    for (std::size_t i = 0; i < parts.size(); i++) out += (i ? std::string(between) : std::string()) + parts[i];
    return out;
}

std::string ids(const std::vector<Track> &tracks) {
    std::vector<std::string> parts;
    for (const Track &t : tracks) parts.push_back(std::to_string(t.tid));
    return join(parts, ",");
}

} // namespace

std::span<const Category> audio_categories() {
    return kAudio;
}
std::span<const Category> subtitle_categories() {
    return kSubs;
}

std::string classify_audio(std::string_view codec, std::string_view codec_id) {
    const std::string c = py::lower_for_compare(codec);
    const std::string cid = upper_for_compare(codec_id);

    // lossless first: these must win over what the names below would match
    if (has(c, "truehd") || cid == "A_TRUEHD") return {};
    if (has(c, "master audio")) return {};
    if (has(c, "flac") || cid == "A_FLAC") return {};
    if (has(c, "alac") || cid == "A_ALAC") return {};
    if (cid.starts_with("A_PCM") || c.starts_with("pcm") || has(c, "wavpack")) return {};

    if (cid == "A_DTS" || c.starts_with("dts"))
        return has(c, "high resolution") || has(c, "express") ? "dts_hra" : "dts_core";
    if (cid == "A_EAC3" || has(c, "e-ac-3") || has(c, "eac3") || has(c, "eac-3")) return "eac3";
    if (cid == "A_AC3" || c == "ac-3" || c == "ac3" || has(c, "ac-3")) return "ac3";
    if (cid.starts_with("A_AAC") || has(c, "aac")) return "aac";
    if (cid == "A_MPEG/L3" || cid == "A_MPEG/L2" || has(c, "mp3") || c.starts_with("mpeg")) return "mp3";
    if (cid == "A_OPUS" || has(c, "opus")) return "opus";
    if (cid == "A_VORBIS" || has(c, "vorbis")) return "vorbis";
    return {}; // not known: kept
}

std::string classify_subtitle(std::string_view codec, std::string_view codec_id) {
    const std::string c = py::lower_for_compare(codec);
    const std::string cid = upper_for_compare(codec_id);
    if (cid == "S_TEXT/UTF8" || cid == "S_TEXT/SRT" || has(c, "subrip")) return "srt";
    if (cid == "S_TEXT/ASS" || cid == "S_TEXT/SSA" || cid == "S_ASS" || cid == "S_SSA" || has(c, "substation"))
        return "ass";
    if (cid == "S_HDMV/PGS" || has(c, "pgs")) return "pgs";
    if (cid == "S_VOBSUB" || has(c, "vobsub")) return "vobsub";
    return {};
}

std::vector<std::string> parse_lang_list(std::string_view text) {
    // re.split(r"[,;\s]+", text.strip().lower()), the empty pieces left out
    std::string lowered = py::lower(text);
    for (char &c : lowered)
        if (c == ',' || c == ';') c = ' ';
    return py::split(lowered);
}

FileAnalysis analysis_from_json(const std::string &path, std::string_view json_text) {
    FileAnalysis fa;
    fa.path = path;
    json data;
    try {
        data = json::parse(json_text);
    } catch (const json::exception &e) {
        fa.error = std::format("analyze failed: {}", e.what());
        return fa;
    }
    if (!data.is_object()) {
        fa.error = "analyze failed: mkvmerge's answer is not a JSON object";
        return fa;
    }
    if (const auto errors = data.find("errors"); errors != data.end() && errors->is_array() && !errors->empty()) {
        std::vector<std::string> parts;
        for (const json &e : *errors) parts.push_back(e.is_string() ? e.get<std::string>() : e.dump());
        fa.error = join(parts, "; ");
        return fa;
    }
    if (const auto container = data.find("container"); container != data.end() && container->is_object())
        if (const auto props = container->find("properties"); props != container->end() && props->is_object())
            fa.title = text_of(*props, "title", "");
    const auto tracks = data.find("tracks");
    if (tracks == data.end() || !tracks->is_array()) return fa;
    for (const json &t : *tracks) {
        if (!t.is_object()) continue;
        const std::string type = text_of(t, "type", "");
        if (type == "video") {
            fa.n_video++;
            continue;
        }
        if (type != "audio" && type != "subtitles") continue;
        const auto found = t.find("properties");
        const json props = found != t.end() && found->is_object() ? *found : json::object();
        Track track;
        const auto id = t.find("id");
        track.tid = id != t.end() && id->is_number_integer() ? id->get<std::int64_t>() : 0;
        track.codec = text_of(t, "codec", "?");
        track.codec_id = text_of(props, "codec_id", "");
        track.language = text_of(props, "language", "und");
        track.lang_ietf = text_of(props, "language_ietf", "");
        track.name = text_of(props, "track_name", "");
        track.category = type == "audio" ? classify_audio(track.codec, track.codec_id)
                                         : classify_subtitle(track.codec, track.codec_id);
        (type == "audio" ? fa.audio : fa.subs).push_back(std::move(track));
    }
    return fa;
}

FileAnalysis analyze_file(const std::string &path, const std::atomic<bool> *cancel) {
    std::string out;
    ProcessOptions options;
    options.on_stdout_bytes = [&](std::string_view bytes) { out += bytes; };
    options.on_stderr_line = [](std::string_view) {};
    options.cancel = cancel;
    const auto ran = run_process({kMkvmerge, "-J", path}, options);
    if (!ran) {
        FileAnalysis fa;
        fa.path = path;
        fa.error = std::format("analyze failed: {}", ran.error().text);
        return fa;
    }
    return analysis_from_json(path, out);
}

Plan plan_for_file(const FileAnalysis &fa, const Filters &fs) {
    Plan plan;
    if (!fa.error.empty()) {
        plan.skip = std::format("error: {}", fa.error);
        return plan;
    }
    const std::set<std::string> audio_want = expand_langs(fs.audio_keep_langs);
    const std::set<std::string> sub_want = expand_langs(fs.sub_keep_langs);
    for (const Track &t : fa.audio) {
        const bool keep = lang_keep(t, audio_want, fs.keep_und) && !fs.audio_remove_cats.contains(t.category);
        (keep ? plan.keep_audio : plan.remove_audio).push_back(t);
    }
    for (const Track &t : fa.subs) {
        const bool keep = lang_keep(t, sub_want, fs.keep_und) && !fs.sub_remove_cats.contains(t.category);
        (keep ? plan.keep_subs : plan.remove_subs).push_back(t);
    }
    plan.clear_title = fs.clear_title && !fa.title.empty();

    if (plan.remove_audio.empty() && plan.remove_subs.empty() && !plan.clear_title)
        plan.skip = "nothing matches the filters — nothing to change";
    else if (!fa.audio.empty() && !plan.remove_audio.empty() && plan.keep_audio.empty())
        plan.skip = "would remove ALL audio tracks — skipped for safety";
    return plan;
}

std::string next_output_path(const std::string &source) {
    const std::string folder = py::dirname(source);
    const auto [base, ext] = py::splitext(py::basename(source));
    for (int n = 1;; n++) {
        std::string candidate = py::join(folder, std::format("{} ({}){}", base, n, ext));
        if (!py::getsize(candidate)) return candidate; // os.path.exists (a broken link is not there)
    }
}

std::vector<std::string> build_command(const FileAnalysis &fa, const Plan &plan, const std::string &out_path) {
    std::vector<std::string> cmd = {kMkvmerge, "--gui-mode", "-o", out_path};
    if (!plan.remove_audio.empty()) {
        cmd.emplace_back("--audio-tracks");
        cmd.push_back(ids(plan.keep_audio));
    }
    if (!plan.remove_subs.empty()) {
        if (!plan.keep_subs.empty()) {
            cmd.emplace_back("--subtitle-tracks");
            cmd.push_back(ids(plan.keep_subs));
        } else {
            cmd.emplace_back("--no-subtitles");
        }
    }
    if (plan.clear_title) {
        cmd.emplace_back("--title");
        cmd.emplace_back("");
    }
    cmd.push_back(fa.path);
    return cmd;
}

std::vector<std::string> verify_output(const FileAnalysis &source, const std::string &out_path, const Plan &plan,
                                       const std::atomic<bool> *cancel) {
    if (!py::isfile(out_path) || py::getsize(out_path).value_or(0) == 0) return {"output file missing or empty"};
    const FileAnalysis out = analyze_file(out_path, cancel);
    if (!out.error.empty()) return {std::format("could not re-analyze output: {}", out.error)};

    std::vector<std::string> problems;
    if (out.n_video != source.n_video)
        problems.push_back(std::format("video track count changed ({} -> {})", source.n_video, out.n_video));
    if (plan.clear_title && !out.title.empty())
        problems.push_back(std::format("container title was not cleared (still \"{}\")", out.title));
    const auto check = [&](std::string_view kind, const std::vector<Track> &expected, const std::vector<Track> &got) {
        if (got.size() != expected.size()) {
            problems.push_back(std::format("{} track count is {}, expected {}", kind, got.size(), expected.size()));
            return;
        }
        for (std::size_t i = 0; i < got.size(); i++)
            if (expected[i].codec != got[i].codec)
                problems.push_back(std::format("kept {} track mismatch: expected {}, found {}", kind, expected[i].codec,
                                               got[i].codec));
    };
    check("audio", plan.keep_audio, out.audio);
    check("subtitle", plan.keep_subs, out.subs);
    return problems;
}

std::vector<FileResult> run_process(const std::vector<FileAnalysis> &analyses, const Filters &filters,
                                    const ProcessEvents &events, const std::atomic<bool> *cancel) {
    const auto aborted = [&] { return cancel && cancel->load(); };
    const auto log = [&](const std::string &line) {
        if (events.log) events.log(line);
    };
    const auto file_progress = [&](int percent, const std::string &name) {
        if (events.file_progress) events.file_progress(percent, name);
    };
    std::vector<FileResult> results;
    const std::size_t total = analyses.size();
    for (std::size_t i = 0; i < total; i++) {
        const FileAnalysis &fa = analyses[i];
        const auto progress = [&] {
            if (events.progress) events.progress(i + 1, total);
        };
        if (aborted()) {
            results.push_back({fa.path, "skipped", "aborted by user"});
            continue;
        }
        const std::string name = py::basename(fa.path);
        const Plan plan = plan_for_file(fa, filters);
        if (plan.skip) {
            log(std::format("SKIP  {}: {}", name, *plan.skip));
            results.push_back({fa.path, "skipped", *plan.skip});
            progress();
            continue;
        }

        const std::string out_path = next_output_path(fa.path);
        std::vector<std::string> removed_parts;
        if (!plan.remove_audio.empty()) {
            std::vector<std::string> parts;
            for (const Track &t : plan.remove_audio) parts.push_back(std::format("{} (id {})", t.codec, t.tid));
            removed_parts.push_back("audio: " + join(parts, ", "));
        }
        if (!plan.remove_subs.empty()) {
            std::vector<std::string> parts;
            for (const Track &t : plan.remove_subs)
                parts.push_back(std::format("{} {} (id {})", t.codec, t.language, t.tid));
            removed_parts.push_back("subs: " + join(parts, ", "));
        }
        if (plan.clear_title) removed_parts.push_back(std::format("container title \"{}\"", fa.title));
        const std::string removed_desc = join(removed_parts, "; ");
        log(std::format("MUX   {}: removing {}", name, removed_desc));
        log(std::format("      -> {}", py::basename(out_path)));

        // --gui-mode is what MKVToolNix's own window uses: progress, warnings
        // and errors arrive as "#GUI#..." lines.
        file_progress(0, name);
        std::vector<std::string> errors, warnings;
        ProcessOptions options;
        options.merge_stderr = true;
        options.cancel = cancel;
        options.on_stdout_line = [&](std::string_view raw) {
            std::size_t start = 0;
            while (start <= raw.size()) {
                std::size_t end = raw.find('\r', start);
                if (end == std::string_view::npos) end = raw.size();
                const std::string line = py::strip(raw.substr(start, end - start));
                start = end + 1;
                if (line.empty()) continue;
                const std::string_view view = line;
                if (view.starts_with("#GUI#progress")) {
                    // #GUI#progress\s+(\d+)%
                    const std::string rest = py::strip(view.substr(13));
                    int percent = 0;
                    const auto [end_of_number, ec] = std::from_chars(rest.data(), rest.data() + rest.size(), percent);
                    const bool spaced = view.size() > 13 && rest.size() < view.size() - 13;
                    if (spaced && ec == std::errc() && end_of_number != rest.data() + rest.size() &&
                        *end_of_number == '%') {
                        file_progress(percent, name);
                        continue;
                    }
                }
                if (view.starts_with("#GUI#warning")) {
                    warnings.push_back(py::strip(view.substr(12)));
                    log(std::format("      WARNING: {}", warnings.back()));
                } else if (view.starts_with("#GUI#error")) {
                    errors.push_back(py::strip(view.substr(10)));
                    log(std::format("      ERROR: {}", errors.back()));
                } else if (view.starts_with("#GUI#")) {
                    // the other marks of gui mode (begin, end)
                } else {
                    log(std::format("      {}", line));
                }
            }
        };
        const auto ran = run_process(build_command(fa, plan, out_path), options);
        if (!ran) {
            results.push_back({fa.path, "error", std::format("mkvmerge failed to run: {}", ran.error().text)});
            progress();
            continue;
        }

        if (aborted()) {
            std::remove(out_path.c_str());
            results.push_back({fa.path, "skipped", "aborted by user"});
            progress();
            continue;
        }

        if (ran->exited && ran->code == 2) {
            const std::string detail =
                "mkvmerge error: " + (errors.empty() ? std::string("unknown error") : join(errors, " | "));
            log(std::format("ERROR {}: {}", name, detail));
            std::remove(out_path.c_str());
            results.push_back({fa.path, "error", detail});
            progress();
            continue;
        }

        file_progress(100, name);
        const std::string warn = (ran->exited && ran->code == 1) || !warnings.empty()
                                     ? std::format(" ({} mkvmerge warning(s))", warnings.size())
                                     : std::string();

        const std::vector<std::string> problems = verify_output(fa, out_path, plan, nullptr);
        if (!problems.empty()) {
            const std::string detail = "VERIFY FAILED: " + join(problems, "; ");
            log(std::format("FAIL  {}: {}", name, detail));
            results.push_back({fa.path, "verify-failed", detail});
        } else {
            const std::size_t n_removed = plan.remove_audio.size() + plan.remove_subs.size();
            results.push_back({fa.path, "success",
                               std::format("removed {} track(s) [{}], kept {} audio / {} subs{}, verified OK{} -> {}",
                                           n_removed, removed_desc, plan.keep_audio.size(), plan.keep_subs.size(),
                                           plan.clear_title ? ", title cleared" : "", warn, py::basename(out_path))});
            log(std::format("OK    {}: verified{}", name, warn));
        }
        progress();
    }
    return results;
}

namespace {

void mkv_under(const std::string &folder, std::vector<std::string> &out) {
    const py::Listing listing = py::listdir_walk(folder);
    for (const std::string &name : listing.files)
        if (py::lower_for_compare(name).ends_with(".mkv")) out.push_back(py::join(folder, name));
    for (const std::string &name : listing.dirs) {
        const std::string path = py::join(folder, name);
        if (!py::islink(path)) mkv_under(path, out);
    }
}

} // namespace

std::vector<std::string> mkv_files(const std::vector<std::string> &paths) {
    std::vector<std::string> out;
    for (const std::string &path : paths) {
        if (path.empty()) continue;
        if (py::isdir(path))
            mkv_under(path, out);
        else if (py::lower_for_compare(path).ends_with(".mkv"))
            out.push_back(path);
    }
    return out;
}

} // namespace rtk::mkv_lossless_keeper
