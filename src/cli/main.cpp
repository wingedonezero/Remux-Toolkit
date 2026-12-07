// rtk: the command line. The same code as the window's, without the window:
// what a tool works out can be asked for here, which is how the tests hold
// the native tools against the Python app's.
//
//   rtk --version
//   rtk tools [--json]     every tool, and whether it is ported
//   rtk folders [--json]   the folders the app keeps things in
//
// A ported tool adds its own command: rtk <tool id> ...
//
//   rtk crc_tool crc32 <file>            the file's CRC-32
//   rtk crc_tool md5 <file>              the file's MD5
//   rtk crc_tool names                   JSON on standard input, a list of
//                                        [name, crc]: what each name is
//                                        without its CRC, with that CRC, and
//                                        the CRC it carries
//   rtk crc_tool size <bytes>            a size as the tool shows it
//   rtk crc_tool lines                   JSON on standard input, a list of
//                                        manifest lines: what each is read as
//   rtk crc_tool append [--no-rename] <file>...
//                                        the CRC put in each file's name
//   rtk crc_tool manifest <folder>       the folder's .md5 manifest written
//   rtk crc_tool count <folder>          how many files the folder holds
//   rtk crc_tool verify <path>...        files, manifests and folders checked
//
//   rtk tmm_cleaner scan <folder> [--no-recurse] [--no-images] [--no-nfo] [--subs]
//                                        what would be deleted
//   rtk tmm_cleaner clean <folder> [the same options] [--remove-empty]
//                                        deletes it, for good
//   rtk tmm_cleaner prune <folder>       removes the empty folders under it
//   rtk tmm_cleaner classify             JSON on standard input, a list of
//                                        names: why each would be deleted
//   rtk tmm_cleaner size <bytes>         a size as the tool shows it
//
//   rtk mkv_lossless_keeper classify     JSON on standard input, a list of
//                                        [codec, codec id]: its audio and its
//                                        subtitle category
//   rtk mkv_lossless_keeper langs        JSON on standard input, a list of
//                                        texts: each as a language list
//   rtk mkv_lossless_keeper expand <path>...
//                                        the .mkv files dropped paths give
//   rtk mkv_lossless_keeper analyze <file>...
//   rtk mkv_lossless_keeper plan [filters] <file>...
//                                        each file's analysis, plan and command
//   rtk mkv_lossless_keeper process [filters] <file>...
//                                        the files muxed and read back
//     filters: --remove <keys,> --audio-langs <text> --sub-remove <keys,>
//              --sub-langs <text> --no-keep-und --clear-title
//
//   rtk mkv_splitter info <file>         the file's tracks, length and chapters
//   rtk mkv_splitter analyze <file> [--mode <name>] [--min <minutes>]
//       [--episodes <n>] [--target <minutes>] [--chapters <n,n>] [--timestamps <text>]
//                                        the analysis log and the split points
//   rtk mkv_splitter cases               JSON on standard input, a list of
//                                        {info, mode, ...}: each analysed
//   rtk mkv_splitter timestamps | lists | targets | minutes | commands | shlex | notes
//                                        JSON on standard input, a list: each
//                                        item through that one function
//   rtk mkv_splitter run <command line>  the command run, its lines and exit code
//   rtk mkv_splitter batch <folder> [--remove <n>] [--execute]
//                                        "Remove Chapters from End" over a folder
//
//   rtk media_comparator streams <file>  ffprobe's streams of the file
//   rtk media_comparator hash <method> <file> <index> [<codec name>]
//                                        one stream's MD5 by that method
//   rtk media_comparator compare [--type video|audio|subtitle] [--method <name>] <file 1> <file 2>
//   rtk media_comparator silence <file> <index> [--win <ms>] [--noise <dB>] [--gap <ms>]
//   rtk media_comparator align [--idx1 <n>] [--idx2 <n>] [--manual] [--trim file1|file2]
//       [--offset <ms>] [--sr <Hz>] [--ch <n>] [--win <ms>] [--noise <dB>] [--gap <ms>] <file 1> <file 2>
//
//   rtk video_renamer files <folder>     the video files the renamer takes of a folder
//   rtk video_renamer match [--mode <id or title>] [--language <code>] [--threshold <0-1>]
//       [--workers <n>] [--start <percent>] [--algorithm <1-5>] <reference folder> <remux folder>
//                                        the matching run: its progress, matches and unused references
//   rtk video_renamer peak | invariant | mfcc <file of float samples>
//                                        that mode's fingerprint of 22050 Hz mono sound
//   rtk video_renamer picture <file of RGB> <width> <height>
//                                        the picture's two hashes
//   rtk video_renamer chunk-times | compare-chromaprint | new-names | rename
//                                        JSON on standard input, a list: each item through that function
//                                        (rename renames the [from, to] pairs it is given)
//
//   rtk segment_replacer check <main file> [--chapter <n>] [--use <first>[-<last>]] [--from <ms>] [--to <ms>] <scene>
//   ...
//                                        where each scene goes and whether it can: the frames, the joins, the cuts.
//                                        What is in front of a scene is for that scene: the chapter it is looked for in
//                                        (without: anywhere), which of its file's chapters (without: all of it), and
//                                        the times before and after which the main file keeps its own frames
//   rtk segment_replacer run [the same] [--suffix <text>] [--no-decode-check]
//                                        the checks, then the new file made and checked against its sources
//
//   rtk audio_comparison_analysis tracks <file>
//                                        the file's audio tracks
//   rtk audio_comparison_analysis run [--reference <n>] [--set <setting>=<value>]... <file>[@<stream>] ...
//                                        the files measured, scored and ranked; the reference by its place, from 1;
//                                        @2: the file's stream number 2 (without: its first audio track)
//
// Every tool command answers in JSON.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <json.hpp>

#include "app/catalog.h"
#include "base/folders.h"
#include "base/msg.h"
#include "base/pyos.h"
#include "media/tools.h"
#include "tools/audio_comparison_analysis/audio_comparison_analysis.h"
#include "tools/crc_tool/crc_tool.h"
#include "tools/media_comparator/media_comparator.h"
#include "tools/mkv_lossless_keeper/mkv_lossless_keeper.h"
#include "tools/mkv_splitter/mkv_splitter.h"
#include "tools/segment_replacer/segment_replacer.h"
#include "tools/tmm_cleaner/tmm_cleaner.h"
#include "tools/video_renamer/features.h"
#include "tools/video_renamer/video_renamer.h"

namespace {

int usage() {
    std::fputs(
        "usage: rtk --version\n"
        "       rtk tools [--json]\n"
        "       rtk folders [--json]\n"
        "       rtk crc_tool crc32|md5|names|size|lines|append|manifest|count|verify ...\n"
        "       rtk tmm_cleaner scan|clean|prune|classify|size ...\n"
        "       rtk mkv_lossless_keeper classify|langs|expand|analyze|plan|process ...\n"
        "       rtk media_comparator streams|hash|compare|silence|align ...\n"
        "       rtk video_renamer files|match|chunk-times|compare-chromaprint|new-names|rename ...\n"
        "       rtk segment_replacer check|run <main> [--chapter <n>] [--use <a>-<b>] [--from <ms>] [--to <ms>] "
        "<scene> ...\n"
        "       rtk audio_comparison_analysis tracks|run [--reference <n>] [--set <setting>=<value>] <file>[@<stream>] "
        "...\n"
        "       rtk mkv_splitter info|analyze|cases|timestamps|lists|targets|minutes|commands|shlex|notes|run|batch "
        "...\n",
        stderr);
    return 2;
}

int cmd_tools(bool json) {
    if (json) {
        nlohmann::json out = nlohmann::json::array();
        for (const rtk::ToolInfo &tool : rtk::tools())
            out.push_back({{"id", tool.id}, {"title", tool.title}, {"tab", tool.tab}, {"ported", tool.ported}});
        std::printf("%s\n", out.dump().c_str());
        return 0;
    }
    for (const rtk::ToolInfo &tool : rtk::tools())
        std::printf("%-12s %-26s %.*s\n", tool.ported ? "ported" : "not ported", std::string(tool.id).c_str(),
                    static_cast<int>(tool.title.size()), tool.title.data());
    return 0;
}

int cmd_folders(bool json) {
    const rtk::Folders folders = rtk::app_folders();
    struct Program {
        const char *name;
        rtk::Result<std::string> path;
    };
    const std::vector<Program> programs = {
        {"ffmpeg", rtk::media::our_program("ffmpeg")},
        {"ffprobe", rtk::media::our_program("ffprobe")},
        {"mkvmerge", rtk::media::installed_program("mkvmerge")},
        {"mkvextract", rtk::media::installed_program("mkvextract")},
    };
    if (json) {
        nlohmann::json found = nlohmann::json::object();
        for (const Program &p : programs) found[p.name] = p.path ? nlohmann::json(*p.path) : nlohmann::json(nullptr);
        const nlohmann::json out = {{"home", folders.home},
                                    {"config", folders.config},
                                    {"logs", folders.logs},
                                    {"temp", folders.temp},
                                    {"programs", found}};
        std::printf("%s\n", out.dump().c_str());
        return 0;
    }
    std::printf("home     %s\nconfig   %s\nlogs     %s\ntemp     %s\n", folders.home.c_str(), folders.config.c_str(),
                folders.logs.c_str(), folders.temp.c_str());
    for (const Program &p : programs)
        std::printf("%-10s %s\n", p.name, p.path ? p.path->c_str() : p.path.error().text.c_str());
    return 0;
}

using nlohmann::json;
using Args = std::vector<std::string_view>;

void print(const json &value) {
    // a file name need not be UTF-8: what is not is shown as U+FFFD
    std::printf("%s\n", value.dump(-1, ' ', false, json::error_handler_t::replace).c_str());
}

json read_stdin() {
    const std::string text((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
    return json::parse(text);
}

json error_json(const rtk::Error &error) {
    return {{"error", error.text}, {"code", rtk::number(error.code)}};
}

int cmd_crc_tool(const Args &args) {
    namespace crc = rtk::crc_tool;
    if (args.empty()) return usage();
    const std::string_view what = args[0];
    if ((what == "crc32" || what == "md5") && args.size() == 2) {
        const auto hash =
            what == "crc32" ? crc::compute_crc32(std::string(args[1])) : crc::compute_md5(std::string(args[1]));
        print(hash ? json{{"hash", *hash}} : error_json(hash.error()));
        return hash ? 0 : 1;
    }
    if (what == "names" && args.size() == 1) {
        json out = json::array();
        for (const json &item : read_stdin()) {
            const std::string name = item.at(0), value = item.at(1);
            const auto found = crc::crc_in_name(name);
            out.push_back({{"strip", crc::strip_crc_from_name(name)},
                           {"append", crc::append_crc_to_name(name, value)},
                           {"crc", found ? json(*found) : json(nullptr)}});
        }
        print(out);
        return 0;
    }
    if (what == "size" && args.size() == 2) {
        print({{"text", crc::format_size(std::strtoull(std::string(args[1]).c_str(), nullptr, 10))}});
        return 0;
    }
    if (what == "lines" && args.size() == 1) {
        json out = json::array();
        for (const json &item : read_stdin()) {
            const auto line = crc::parse_manifest_line(item.get<std::string>());
            out.push_back(line ? json{line->hash, line->path} : json(nullptr));
        }
        print(out);
        return 0;
    }
    if (what == "append" && args.size() >= 2) {
        bool rename = true;
        std::vector<crc::AppendRow> rows;
        for (std::size_t i = 1; i < args.size(); i++) {
            if (args[i] == "--no-rename")
                rename = false;
            else
                rows.push_back({static_cast<int>(rows.size()), std::string(args[i])});
        }
        json out = json::array();
        crc::AppendEvents events;
        events.done = [&](int row, const std::string &old_name, const std::string &new_name, const std::string &value) {
            out.push_back({{"row", row}, {"old", old_name}, {"new", new_name}, {"crc", value}});
        };
        events.error = [&](int row, const std::string &error) { out.push_back({{"row", row}, {"error", error}}); };
        crc::run_append(rows, rename, events);
        print(out);
        return 0;
    }
    if (what == "manifest" && args.size() == 2) {
        const auto made = crc::run_manifest(std::string(args[1]), {});
        print(made ? json{{"manifest", made->manifest_path}, {"files", made->files}, {"bytes", made->bytes}}
                   : error_json(made.error()));
        return made ? 0 : 1;
    }
    if (what == "count" && args.size() == 2) {
        print({{"files", crc::count_files(std::string(args[1]))}});
        return 0;
    }
    if (what == "verify" && args.size() >= 2) {
        std::vector<std::string> paths(args.begin() + 1, args.end());
        const auto tasks = crc::verify_tasks(paths);
        json listed = json::array(), results = json::array();
        for (const auto &task : tasks)
            listed.push_back({{"type", task.kind == crc::VerifyTask::Kind::Crc ? "crc" : "md5"},
                              {"path", task.path},
                              {"base_dir", task.base_dir}});
        crc::VerifyEvents events;
        std::size_t total = 0;
        events.result = [&](std::size_t task, const std::string &path, bool ok, const std::string &detail) {
            results.push_back({{"task", task}, {"path", path}, {"ok", ok}, {"detail", detail}});
        };
        events.progress = [&](std::size_t, std::size_t of) { total = of; };
        const auto counts = crc::run_verify(tasks, events);
        print({{"tasks", listed},
               {"results", results},
               {"passed", counts.passed},
               {"failed", counts.failed},
               {"total", total}});
        return 0;
    }
    return usage();
}

int cmd_tmm_cleaner(const Args &args) {
    namespace tmm = rtk::tmm_cleaner;
    if (args.empty()) return usage();
    const std::string_view what = args[0];
    if (what == "size" && args.size() == 2) {
        print({{"text", tmm::human_size(std::strtoull(std::string(args[1]).c_str(), nullptr, 10))}});
        return 0;
    }
    tmm::Options options;
    bool remove_empty = false;
    std::vector<std::string> rest;
    for (std::size_t i = 1; i < args.size(); i++) {
        if (args[i] == "--no-recurse")
            options.recurse = false;
        else if (args[i] == "--no-images")
            options.del_images = false;
        else if (args[i] == "--no-nfo")
            options.del_nfo = false;
        else if (args[i] == "--subs")
            options.del_subs = true;
        else if (args[i] == "--remove-empty")
            remove_empty = true;
        else
            rest.emplace_back(args[i]);
    }
    if (what == "classify" && rest.empty()) {
        json out = json::array();
        for (const json &item : read_stdin()) {
            const std::string reason = tmm::classify(item.get<std::string>(), options);
            out.push_back(reason.empty() ? json(nullptr) : json(reason));
        }
        print(out);
        return 0;
    }
    if (rest.size() != 1) return usage();
    const std::string folder = rtk::py::realpath(rest[0]);
    if (what == "prune") {
        print({{"removed_dirs", tmm::remove_empty_dirs(folder)}});
        return 0;
    }
    if (what != "scan" && what != "clean") return usage();
    const auto entries = tmm::scan_folder(folder, options);
    json listed = json::array();
    for (const auto &e : entries)
        listed.push_back({{"path", e.path},
                          {"rel", e.rel},
                          {"size", e.size},
                          {"reason", e.reason},
                          {"label", tmm::reason_label(e.reason)}});
    if (what == "scan") {
        print(listed);
        return 0;
    }
    json failed = json::array();
    std::size_t deleted = 0;
    std::uint64_t freed = 0;
    for (const auto &e : entries) {
        if (auto r = tmm::remove_file(e.path); r) {
            deleted++;
            freed += e.size;
        } else {
            failed.push_back({{"path", e.path}, {"error", r.error().text}});
        }
    }
    print({{"deleted", deleted},
           {"freed", freed},
           {"failed", failed},
           {"removed_dirs", remove_empty ? tmm::remove_empty_dirs(folder) : 0}});
    return 0;
}

json none_or(const std::string &text) {
    return text.empty() ? json(nullptr) : json(text);
}

json tracks_json(const std::vector<rtk::mkv_lossless_keeper::Track> &tracks) {
    json out = json::array();
    for (const auto &t : tracks)
        out.push_back({{"tid", t.tid},
                       {"codec", t.codec},
                       {"codec_id", t.codec_id},
                       {"language", t.language},
                       {"lang_ietf", t.lang_ietf},
                       {"name", t.name},
                       {"category", none_or(t.category)}});
    return out;
}

json analysis_json(const rtk::mkv_lossless_keeper::FileAnalysis &fa) {
    return {{"path", fa.path},
            {"audio", tracks_json(fa.audio)},
            {"subs", tracks_json(fa.subs)},
            {"n_video", fa.n_video},
            {"title", fa.title},
            {"error", fa.error}};
}

int cmd_mkv_lossless_keeper(const Args &args) {
    namespace keeper = rtk::mkv_lossless_keeper;
    if (args.empty()) return usage();
    const std::string_view what = args[0];
    if (what == "classify" && args.size() == 1) {
        json out = json::array();
        for (const json &item : read_stdin()) {
            const std::string codec = item.at(0), id = item.at(1);
            out.push_back({none_or(keeper::classify_audio(codec, id)), none_or(keeper::classify_subtitle(codec, id))});
        }
        print(out);
        return 0;
    }
    if (what == "langs" && args.size() == 1) {
        json out = json::array();
        for (const json &item : read_stdin()) out.push_back(keeper::parse_lang_list(item.get<std::string>()));
        print(out);
        return 0;
    }
    keeper::Filters filters;
    std::vector<std::string> files;
    const auto keys = [](std::string_view text) {
        std::set<std::string> out;
        for (const std::string &key : keeper::parse_lang_list(text)) out.insert(key);
        return out;
    };
    for (std::size_t i = 1; i < args.size(); i++) {
        const bool more = i + 1 < args.size();
        if (args[i] == "--remove" && more)
            filters.audio_remove_cats = keys(args[++i]);
        else if (args[i] == "--sub-remove" && more)
            filters.sub_remove_cats = keys(args[++i]);
        else if (args[i] == "--audio-langs" && more)
            filters.audio_keep_langs = keeper::parse_lang_list(args[++i]);
        else if (args[i] == "--sub-langs" && more)
            filters.sub_keep_langs = keeper::parse_lang_list(args[++i]);
        else if (args[i] == "--no-keep-und")
            filters.keep_und = false;
        else if (args[i] == "--clear-title")
            filters.clear_title = true;
        else
            files.emplace_back(args[i]);
    }
    if (files.empty()) return usage();
    if (what == "expand") {
        print(keeper::mkv_files(files));
        return 0;
    }
    std::vector<keeper::FileAnalysis> analyses;
    for (const std::string &file : files) analyses.push_back(keeper::analyze_file(file));
    if (what == "analyze") {
        json out = json::array();
        for (const auto &fa : analyses) out.push_back(analysis_json(fa));
        print(out);
        return 0;
    }
    if (what == "plan") {
        json out = json::array();
        for (const auto &fa : analyses) {
            const keeper::Plan plan = keeper::plan_for_file(fa, filters);
            const std::string out_path = keeper::next_output_path(fa.path);
            out.push_back({{"keep_audio", tracks_json(plan.keep_audio)},
                           {"remove_audio", tracks_json(plan.remove_audio)},
                           {"keep_subs", tracks_json(plan.keep_subs)},
                           {"remove_subs", tracks_json(plan.remove_subs)},
                           {"clear_title", plan.clear_title},
                           {"skip", plan.skip ? json(*plan.skip) : json(nullptr)},
                           {"out_path", out_path},
                           {"command", keeper::build_command(fa, plan, out_path)},
                           {"noop", filters.is_noop()}});
        }
        print(out);
        return 0;
    }
    if (what == "process") {
        json log = json::array(), progress = json::array(), file_progress = json::array(), results = json::array();
        keeper::ProcessEvents events;
        events.log = [&](const std::string &line) { log.push_back(line); };
        events.progress = [&](std::size_t done, std::size_t total) { progress.push_back({done, total}); };
        events.file_progress = [&](int percent, const std::string &name) { file_progress.push_back({percent, name}); };
        for (const auto &r : keeper::run_process(analyses, filters, events))
            results.push_back({r.path, r.status, r.detail});
        print({{"log", log}, {"progress", progress}, {"file_progress", file_progress}, {"results", results}});
        return 0;
    }
    return usage();
}

json splitter_info_json(const rtk::mkv_splitter::MkvInfo &info) {
    json tracks = json::array(), chapters = json::array();
    for (const auto &t : info.tracks)
        tracks.push_back({{"id", t.id}, {"type", t.type}, {"codec", t.codec}, {"language", t.language}});
    for (const auto &c : info.chapters) chapters.push_back({c.time_start, c.title});
    return {{"duration", info.duration_ns}, {"tracks", tracks}, {"chapters", chapters}};
}

json splitter_analysis_json(const rtk::mkv_splitter::MkvInfo &info, const rtk::mkv_splitter::Params &params) {
    namespace splitter = rtk::mkv_splitter;
    json out = json::object();
    if (const auto rows = splitter::build_chapter_rows(info)) {
        json listed = json::array();
        for (const auto &r : *rows)
            listed.push_back({{"num", r.num},
                              {"start_min", r.start_min},
                              {"duration_min", r.duration_min},
                              {"title", r.title},
                              {"start_str", r.start_str}});
        out["rows"] = listed;
    } else {
        out["rows_error"] = rows.error().text;
    }
    if (const auto analysis = splitter::analyze_chapters(info, params)) {
        out["log"] = analysis->log;
        out["split_points"] = analysis->split_points;
    } else {
        out["error"] = analysis.error().text;
    }
    return out;
}

int cmd_mkv_splitter(const Args &args) {
    namespace splitter = rtk::mkv_splitter;
    if (args.empty()) return usage();
    const std::string_view what = args[0];
    const auto text_or_error = [](const auto &result, const char *key, auto value) {
        return result ? json{{key, value(*result)}} : json{{"error", result.error().text}};
    };
    if (args.size() == 1) {
        json out = json::array();
        if (what == "cases") {
            for (const json &item : read_stdin()) {
                splitter::MkvInfo info;
                info.duration_ns = item.at("info").at("duration");
                for (const json &c : item.at("info").at("chapters")) info.chapters.push_back({c.at(0), c.at(1)});
                splitter::Params params;
                params.mode = item.at("mode");
                params.min_duration = item.value("min", 15.0);
                params.num_episodes = item.value("episodes", 2);
                params.target_duration = item.value("target", 23.0);
                params.manual_chapters = item.value("chapters", std::vector<int>{});
                params.manual_timestamps = item.value("timestamps", std::string());
                out.push_back(splitter_analysis_json(info, params));
            }
        } else if (what == "timestamps") {
            for (const json &item : read_stdin()) {
                const auto one = splitter::normalize_timestamp(item.get<std::string>());
                out.push_back(one ? json{one->first, one->second} : json{{"error", one.error().text}});
            }
        } else if (what == "lists") {
            for (const json &item : read_stdin()) {
                const auto list = splitter::parse_timestamp_list(item.get<std::string>());
                out.push_back(list ? json{list->stamps, list->seconds, list->warnings}
                                   : json{{"error", list.error().text}});
            }
        } else if (what == "targets") {
            for (const json &item : read_stdin())
                out.push_back(text_or_error(splitter::parse_target_duration(item.get<std::string>()), "minutes",
                                            [](double m) { return m; }));
        } else if (what == "minutes") {
            for (const json &item : read_stdin()) out.push_back(splitter::format_target_duration(item.get<double>()));
        } else if (what == "commands") {
            for (const json &item : read_stdin()) {
                std::vector<splitter::TrackMod> mods;
                for (const json &m : item.at("mods")) mods.push_back({m.at(0), m.at(1)});
                out.push_back(splitter::generate_mkvmerge_command(item.at("path"), item.at("points"), mods,
                                                                  item.at("kind").get<std::string>()));
            }
        } else if (what == "shlex") {
            for (const json &item : read_stdin())
                out.push_back(text_or_error(splitter::shlex_split(item.get<std::string>()), "words",
                                            [](const auto &w) { return w; }));
        } else if (what == "notes") {
            for (const json &item : read_stdin())
                out.push_back(splitter::drop_notes(item.at("paths"), item.at("mode").get<std::string>()));
        } else {
            return usage();
        }
        print(out);
        return 0;
    }
    if (what == "run" && args.size() == 2) {
        json lines = json::array();
        const auto ran =
            splitter::run_command_line(std::string(args[1]), [&](const std::string &line) { lines.push_back(line); });
        print(ran ? json{{"lines", lines}, {"code", *ran ? json(**ran) : json(nullptr)}}
                  : json{{"error", ran.error().text}});
        return 0;
    }
    splitter::Params params;
    int remove = 1;
    bool execute = false;
    std::vector<std::string> rest;
    for (std::size_t i = 1; i < args.size(); i++) {
        const bool more = i + 1 < args.size();
        const auto next = [&] { return std::string(args[++i]); };
        if (args[i] == "--mode" && more)
            params.mode = next();
        else if (args[i] == "--min" && more)
            params.min_duration = std::strtod(next().c_str(), nullptr);
        else if (args[i] == "--target" && more)
            params.target_duration = std::strtod(next().c_str(), nullptr);
        else if (args[i] == "--episodes" && more)
            params.num_episodes = std::atoi(next().c_str());
        else if (args[i] == "--remove" && more)
            remove = std::atoi(next().c_str());
        else if (args[i] == "--timestamps" && more)
            params.manual_timestamps = next();
        else if (args[i] == "--chapters" && more)
            for (const std::string &n : rtk::mkv_lossless_keeper::parse_lang_list(next()))
                params.manual_chapters.push_back(std::atoi(n.c_str()));
        else if (args[i] == "--execute")
            execute = true;
        else
            rest.emplace_back(args[i]);
    }
    if (rest.size() != 1) return usage();
    if (what == "batch") {
        const auto files = splitter::mkv_files_in(rest[0]);
        const auto plan = splitter::analyze_batch(files, remove);
        if (!plan) {
            print({{"error", plan.error().text}});
            return 0;
        }
        json out = {{"files", files}, {"log", plan->log}, {"commands", plan->commands}};
        if (execute) {
            json lines = json::array();
            const auto code =
                splitter::run_batch(plan->commands, [&](const std::string &line) { lines.push_back(line); });
            out["lines"] = lines;
            out["code"] = code ? json(*code) : json(nullptr);
        }
        print(out);
        return 0;
    }
    const auto info = splitter::get_mkv_info(rest[0]);
    if (!info) {
        print({{"error", info.error().text}});
        return 0;
    }
    if (what == "info") {
        print(splitter_info_json(*info));
        return 0;
    }
    if (what == "analyze") {
        json out = splitter_analysis_json(*info, params);
        out["info"] = splitter_info_json(*info);
        print(out);
        return 0;
    }
    return usage();
}

int cmd_media_comparator(const Args &args) {
    namespace cmp = rtk::media_comparator;
    if (args.empty()) return usage();
    const std::string_view what = args[0];
    cmp::CompareParams compare;
    cmp::AlignParams align;
    align.sample_rate = 48000;
    std::vector<std::string> rest;
    for (std::size_t i = 1; i < args.size(); i++) {
        const bool more = i + 1 < args.size();
        const auto number = [&] { return std::atoi(std::string(args[++i]).c_str()); };
        if (args[i] == "--type" && more)
            compare.stream_type = args[++i];
        else if (args[i] == "--method" && more)
            compare.method = args[++i];
        else if (args[i] == "--idx1" && more)
            align.idx1 = number();
        else if (args[i] == "--idx2" && more)
            align.idx2 = number();
        else if (args[i] == "--offset" && more)
            align.offset_ms = number();
        else if (args[i] == "--sr" && more)
            align.sample_rate = number();
        else if (args[i] == "--ch" && more)
            align.channels = number();
        else if (args[i] == "--win" && more)
            align.window_ms = number();
        else if (args[i] == "--noise" && more)
            align.noise_db = number();
        else if (args[i] == "--gap" && more)
            align.min_gap_ms = number();
        else if (args[i] == "--trim" && more)
            align.trim_file1 = args[++i] != "file2";
        else if (args[i] == "--manual")
            align.auto_detect = false;
        else
            rest.emplace_back(args[i]);
    }
    if (what == "streams" && rest.size() == 1) {
        const auto streams = cmp::get_stream_info(rest[0]);
        if (!streams) {
            print({{"error", streams.error().text}});
            return 0;
        }
        json out = json::array();
        for (const auto &s : *streams)
            out.push_back({{"index", s.index}, {"codec_type", s.codec_type}, {"codec_name", s.codec_name}});
        print(out);
        return 0;
    }
    if (what == "hash" && (rest.size() == 3 || rest.size() == 4)) {
        const auto hash =
            cmp::hash_stream(rest[0], rest[1], std::atoll(rest[2].c_str()), rest.size() == 4 ? rest[3] : std::string());
        print(hash ? json{{"hash", *hash}} : json{{"error", hash.error().text}});
        return 0;
    }
    if (what == "silence" && rest.size() == 2) {
        print({{"ms", cmp::measure_leading_silence_ms(rest[0], std::atoll(rest[1].c_str()), align.window_ms,
                                                      align.noise_db, align.min_gap_ms)}});
        return 0;
    }
    if (what == "compare" && rest.size() == 2) {
        compare.file1 = rest[0];
        compare.file2 = rest[1];
        json progress = json::array();
        const auto report = cmp::run_comparison(compare, [&](int percent) { progress.push_back(percent); });
        print({{"report", report ? json(*report) : json(nullptr)}, {"progress", progress}});
        return 0;
    }
    if (what == "align" && rest.size() == 2) {
        align.file1 = rest[0];
        align.file2 = rest[1];
        const auto report = cmp::run_aligned_audio(align);
        print({{"report", report ? json(*report) : json(nullptr)}});
        return 0;
    }
    return usage();
}

int cmd_video_renamer(const Args &args) {
    namespace renamer = rtk::video_renamer;
    if (args.empty()) return usage();
    const std::string_view what = args[0];
    renamer::Settings settings;
    std::vector<std::string> rest;
    for (std::size_t i = 1; i < args.size(); i++) {
        const bool more = i + 1 < args.size();
        if (args[i] == "--mode" && more)
            settings.mode = args[++i];
        else if (args[i] == "--language" && more)
            settings.language = args[++i];
        else if (args[i] == "--threshold" && more)
            settings.threshold = std::strtod(std::string(args[++i]).c_str(), nullptr);
        else if (args[i] == "--workers" && more)
            settings.num_workers = std::atoi(std::string(args[++i]).c_str());
        else if (args[i] == "--start" && more)
            settings.analysis_start_percent = std::atoi(std::string(args[++i]).c_str());
        else if (args[i] == "--algorithm" && more)
            settings.chromaprint_algorithm = std::atoi(std::string(args[++i]).c_str());
        else
            rest.emplace_back(args[i]);
    }
    if (what == "files" && rest.size() == 1) {
        print(renamer::video_files(rest[0]));
        return 0;
    }
    if (what == "chunk-times" && rest.empty()) {
        json out = json::array();
        for (const json &item : read_stdin()) out.push_back(renamer::correlation_chunk_times(item.get<double>()));
        print(out);
        return 0;
    }
    if (what == "compare-chromaprint" && rest.empty()) {
        json out = json::array();
        for (const json &item : read_stdin()) {
            const renamer::ChromaprintFingerprint a{item.at(0).at(0), item.at(0).at(1)},
                b{item.at(1).at(0), item.at(1).at(1)};
            out.push_back(renamer::compare_chromaprint(a, b));
        }
        print(out);
        return 0;
    }
    if (what == "new-names" && rest.empty()) {
        json out = json::array();
        for (const json &item : read_stdin()) out.push_back(renamer::renamed_path(item.at(0), item.at(1)));
        print(out);
        return 0;
    }
    if (what == "rename" && rest.empty()) {
        std::vector<std::pair<std::string, std::string>> renames;
        for (const json &item : read_stdin()) renames.emplace_back(item.at(0), item.at(1));
        const auto outcome = renamer::rename_files(renames);
        print({{"renamed", outcome.renamed}, {"errors", outcome.errors}});
        return 0;
    }
    if ((what == "peak" || what == "invariant" || what == "mfcc") && rest.size() == 1) {
        // a file of 32-bit float samples (22050 Hz, one channel)
        std::ifstream in(rest[0], std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<float> audio(bytes.size() / sizeof(float));
        if (!audio.empty()) std::memcpy(audio.data(), bytes.data(), audio.size() * sizeof(float));
        if (what == "mfcc") {
            print(renamer::mfcc_features(audio));
            return 0;
        }
        const auto fp =
            renamer::peak_fingerprint(audio, what == "peak" ? renamer::PeakKind::Peak : renamer::PeakKind::Invariant);
        json out = json::object();
        if (fp)
            for (const auto &[hash, time] : *fp) out[renamer::peak_hash_hex(hash)] = time;
        print(fp ? out : json(nullptr));
        return 0;
    }
    if ((what == "picture" || what == "grey") && rest.size() >= 3) {
        // a file of 8-bit RGB, then its width and height (grey: then the width and height to bring it to)
        std::ifstream in(rest[0], std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const std::span<const std::uint8_t> rgb(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size());
        const int width = std::atoi(rest[1].c_str()), height = std::atoi(rest[2].c_str());
        if (what == "picture") {
            const auto hash = renamer::picture_hash(rgb, width, height);
            print({{"phash", hash.phash}, {"dhash", hash.dhash}});
        } else if (rest.size() == 5) {
            print(renamer::grey_resized(rgb, width, height, std::atoi(rest[3].c_str()), std::atoi(rest[4].c_str())));
        }
        return 0;
    }
    if (what == "match" && rest.size() == 2) {
        json events = json::array();
        renamer::Events on;
        on.progress = [&](const std::string &message, int percent) {
            events.push_back({{"type", "progress"}, {"message", message}, {"value", percent}});
        };
        on.match_list = [&](const std::string &remux, const std::vector<renamer::Match> &matches) {
            json list = json::array();
            for (const auto &m : matches) list.push_back({{"ref", m.ref}, {"score", m.score}, {"info", m.info}});
            events.push_back({{"type", "match_list"}, {"remux", remux}, {"matches", list}});
        };
        on.contested_ref = [&](const std::string &ref, const std::vector<std::string> &by) {
            events.push_back({{"type", "contested_ref"}, {"ref", ref}, {"remuxes", by}});
        };
        on.unused_ref = [&](const std::string &ref) { events.push_back({{"type", "unused_ref"}, {"ref", ref}}); };
        const auto cache = renamer::make_cache();
        const auto done =
            renamer::run_matching(renamer::video_files(rest[0]), renamer::video_files(rest[1]), settings, *cache, on);
        print(events);
        return done ? 0 : 1;
    }
    return usage();
}

int cmd_audio_comparison_analysis(const Args &args) {
    namespace audio = rtk::audio_comparison_analysis;
    if (args.empty()) return usage();
    if (args[0] == "tracks" && args.size() == 2) {
        json out = json::array();
        for (const audio::Track &t : audio::audio_tracks(std::string(args[1])))
            out.push_back({{"index", t.index},
                           {"codec", t.codec},
                           {"language", t.language},
                           {"title", t.title},
                           {"channels", t.channels},
                           {"bitrate_kbps", t.bitrate_kbps},
                           {"start_s", t.start_s},
                           {"label", t.label()}});
        print(out);
        return 0;
    }
    if (args[0] != "run") return usage();
    audio::Settings settings;
    std::optional<std::size_t> reference;
    std::vector<audio::Source> sources;
    for (std::size_t i = 1; i < args.size(); i++) {
        if (args[i] == "--reference" && i + 1 < args.size()) {
            reference = static_cast<std::size_t>(std::atoi(std::string(args[++i]).c_str())) - 1;
        } else if (args[i] == "--set" && i + 1 < args.size()) {
            const std::string_view set = args[++i];
            const std::size_t equals = set.find('=');
            bool known = false;
            for (const audio::SettingInfo &info : audio::settings_info())
                if (equals != std::string_view::npos && info.key == set.substr(0, equals)) {
                    info.set(settings, std::strtod(std::string(set.substr(equals + 1)).c_str(), nullptr));
                    known = true;
                }
            if (!known) return usage();
        } else {
            audio::Source source{std::string(args[i]), -1};
            // (only digits behind the last @ are a stream's number: a name may hold one too)
            if (const std::size_t at = source.path.rfind('@');
                at != std::string::npos && at + 1 < source.path.size() &&
                source.path.find_first_not_of("0123456789", at + 1) == std::string::npos) {
                source.stream = std::atoi(source.path.c_str() + at + 1);
                source.path.resize(at);
            }
            sources.push_back(std::move(source));
        }
    }
    if (sources.empty()) return usage();
    const auto found =
        audio::analyze(sources, reference, settings, rtk::app_folders().tool_temp("audio_comparison_analysis"));
    if (!found) {
        print(error_json(found.error()));
        return 1;
    }
    json out = json::parse(audio::to_json(*found, settings));
    out["same_sound"] = audio::same_sound_text(*found);
    out["verdict"] = audio::verdict_text(*found);
    print(out);
    return 0;
}

int cmd_segment_replacer(const Args &args) {
    namespace seg = rtk::segment_replacer;
    if (args.empty()) return usage();
    const std::string_view what = args[0];
    seg::Request request;
    request.temp_folder = rtk::app_folders().tool_temp("segment_replacer");
    seg::Part next; // the scene that comes, as far as it has been told of
    for (std::size_t i = 1; i < args.size(); i++) {
        const bool more = i + 1 < args.size();
        const auto number = [&] { return std::atoll(std::string(args[++i]).c_str()); };
        if (args[i] == "--chapter" && more) {
            next.chapter = static_cast<int>(number());
        } else if (args[i] == "--use" && more) {
            const std::string use(args[++i]);
            next.use_first = std::atoi(use.c_str());
            const std::size_t dash = use.find('-');
            next.use_last = dash == std::string::npos ? next.use_first : std::atoi(use.c_str() + dash + 1);
        } else if (args[i] == "--from" && more) {
            next.from_ms = number();
        } else if (args[i] == "--to" && more) {
            next.to_ms = number();
        } else if (args[i] == "--suffix" && more) {
            request.suffix = args[++i];
        } else if (args[i] == "--no-decode-check") {
            request.decode_check = false;
        } else if (request.main_file.empty()) {
            request.main_file = args[i];
        } else {
            next.file = args[i];
            request.parts.push_back(next);
            next = {};
        }
    }
    if ((what != "check" && what != "run") || request.parts.empty()) return usage();
    const auto findings = [](const std::vector<seg::Finding> &list) {
        json out = json::array();
        for (const auto &f : list)
            out.push_back({{"name", f.name},
                           {"verdict", f.verdict == seg::Verdict::Pass   ? "pass"
                                       : f.verdict == seg::Verdict::Note ? "note"
                                                                         : "fail"},
                           {"text", f.text}});
        return out;
    };
    const auto report = seg::check(request);
    if (!report) {
        print({{"error", report.error().text}});
        return 0;
    }
    json out = {{"ready", report->ready}, {"findings", findings(report->findings)}, {"parts", json::array()}};
    for (const seg::Placed &p : report->parts) {
        json stretches = json::array();
        for (const auto &s : p.differing) stretches.push_back({s.first, s.last, s.clearest});
        out["parts"].push_back({{"ready", p.ready},
                                {"main", {p.main_first, p.main_end}},
                                {"replacement", {p.replacement_first, p.replacement_end}},
                                {"frames_alike", p.frames_alike},
                                {"differing", stretches},
                                {"findings", findings(p.findings)}});
    }
    if (what == "run" && report->ready) {
        const auto outcome = seg::replace(request, *report);
        if (!outcome)
            out["run_error"] = outcome.error().text;
        else
            out["run"] = {{"ok", outcome->ok}, {"output", outcome->output}, {"findings", findings(outcome->findings)}};
    }
    print(out);
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    if (args.empty()) return usage();
    try {
        if (args[0] == "crc_tool") return cmd_crc_tool(Args(args.begin() + 1, args.end()));
        if (args[0] == "tmm_cleaner") return cmd_tmm_cleaner(Args(args.begin() + 1, args.end()));
        if (args[0] == "media_comparator") return cmd_media_comparator(Args(args.begin() + 1, args.end()));
        if (args[0] == "audio_comparison_analysis")
            return cmd_audio_comparison_analysis(Args(args.begin() + 1, args.end()));
        if (args[0] == "segment_replacer") return cmd_segment_replacer(Args(args.begin() + 1, args.end()));
        if (args[0] == "video_renamer") return cmd_video_renamer(Args(args.begin() + 1, args.end()));
        if (args[0] == "mkv_splitter") return cmd_mkv_splitter(Args(args.begin() + 1, args.end()));
        if (args[0] == "mkv_lossless_keeper") return cmd_mkv_lossless_keeper(Args(args.begin() + 1, args.end()));
    } catch (const nlohmann::json::exception &e) {
        std::fprintf(stderr, "rtk: %s\n", e.what());
        return 2;
    }
    const bool json = args.size() == 2 && args[1] == "--json";
    if (args.size() > 2 || (args.size() == 2 && !json)) return usage();
    if (args[0] == "--version" && !json) {
        std::printf("rtk %s\n", RTK_VERSION);
        return 0;
    }
    if (args[0] == "tools") return cmd_tools(json);
    if (args[0] == "folders") return cmd_folders(json);
    return usage();
}
