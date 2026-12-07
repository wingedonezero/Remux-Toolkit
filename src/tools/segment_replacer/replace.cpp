// The replacement itself and the checks after it (segment_replacer.h): the
// video streams cut into frames by Disc-Remuxer's frame cutter, the frames
// wanted written one after the other, the result muxed with the main file's
// other tracks, and the new file held against its sources.

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <thread>

#include <unistd.h>

#include <json.hpp>
#include <parse/split.h>

#include "base/folders.h"
#include "base/log.h"
#include "base/md5.h"
#include "base/process.h"
#include "base/pyos.h"
#include "base/pytext.h"
#include "tools/segment_replacer/internal.h"

namespace rtk::segment_replacer {

namespace {

using nlohmann::json;

std::unexpected<Error> stop(std::string text) {
    return fail(Msg::None, std::move(text));
}

// One frame of a video stream as it is stored: its bytes (start codes and
// all), whether it is a key frame, the MD5 of its picture data (the slices,
// without the settings and notes that travel with them), and whether it
// carries the decoder's settings (which the first frame after a join must).
struct Unit {
    const std::uint8_t *data = nullptr;
    int size = 0;
    bool key = false;
};

// The NAL units of a frame: called with each one's type and bytes (without its start code).
void for_each_nal(const std::uint8_t *data, int size,
                  const std::function<void(int type, const std::uint8_t *nal, int length)> &on_nal) {
    int start = -1;
    for (int i = 0; i + 2 < size; i++) {
        if (data[i] != 0 || data[i + 1] != 0 || data[i + 2] != 1) continue;
        if (start >= 0) {
            int end = i;
            while (end > start && data[end - 1] == 0)
                end--; // the zeros in front of the next start code are not this unit's
            if (end > start) on_nal(data[start] & 0x1f, data + start, end - start);
        }
        start = i + 3;
        i += 2;
    }
    if (start >= 0 && start < size) on_nal(data[start] & 0x1f, data + start, size - start);
}

std::string picture_hash(const Unit &unit) {
    Md5 md5;
    for_each_nal(unit.data, unit.size, [&](int type, const std::uint8_t *nal, int length) {
        if (type >= 1 && type <= 5) md5.update(nal, static_cast<std::size_t>(length)); // the slices
    });
    return md5.hex();
}

bool has_settings(const Unit &unit) {
    bool sps = false, pps = false;
    for_each_nal(unit.data, unit.size, [&](int type, const std::uint8_t *, int) {
        sps = sps || type == 7;
        pps = pps || type == 8;
    });
    return sps && pps;
}

// Reads a file's video as a raw stream (our ffmpeg copies it out, each
// frame's settings written in front of its key frames) and cuts it into
// frames with Disc-Remuxer's cutter. on_unit: each frame, in the order
// stored; it returns false to stop early. Gives the number of frames, or why
// the stream cannot be cut.
Result<std::size_t> walk_frames(const std::string &path, const std::atomic<bool> *cancel,
                                const std::function<bool(std::size_t index, const Unit &unit)> &on_unit) {
    struct Free {
        void operator()(DrSplit *s) const { dr_split_free(&s); }
    };
    std::unique_ptr<DrSplit, Free> split(dr_split_new(DR_SPLIT_H264, nullptr));
    if (!split) return stop("no memory for the frame cutter");
    std::size_t count = 0, stray = 0;
    bool wanted = true;
    std::string problem;
    std::atomic<bool> enough{false};
    const auto drain = [&] {
        DrSplitChunk chunk;
        for (;;) {
            const int r = dr_split_next(split.get(), &chunk);
            if (r < 0) {
                problem = "the video stream cannot be cut into frames";
                return;
            }
            if (r == 0) return;
            // the stream's last frame has nothing after it to end it: it is whole all the same
            if (chunk.status != DR_SPLIT_UNIT && chunk.status != DR_SPLIT_END) {
                stray += static_cast<std::size_t>(chunk.size);
                continue;
            }
            if (!wanted) continue;
            const Unit unit{chunk.data, chunk.size, chunk.pic && chunk.pic->key};
            wanted = on_unit(count++, unit);
            if (!wanted) enough = true;
        }
    };
    ProcessOptions options;
    options.on_stderr_line = [](std::string_view) {};
    options.on_stdout_bytes = [&](std::string_view bytes) {
        if (!problem.empty() || !wanted) return;
        if (dr_split_write(split.get(), reinterpret_cast<const std::uint8_t *>(bytes.data()),
                           static_cast<int>(bytes.size())) < 0) {
            problem = "the frame cutter refused the stream";
            return;
        }
        drain();
    };
    // stopped early when the caller has what it wanted, or the user stops
    std::atomic<bool> halt{false};
    std::thread watch([&] {
        while (!halt.load()) {
            if (enough.load() || (cancel && cancel->load())) halt = true;
            usleep(20000);
        }
    });
    options.cancel = &halt;
    options.kill_grace_ms = 0;
    const auto status = run_process({ours("ffmpeg"), "-nostdin", "-v", "error", "-i", path, "-map", "0:v:0", "-c",
                                     "copy", "-bsf:v", "h264_mp4toannexb", "-f", "h264", "-"},
                                    options);
    const bool stopped_early = enough.load();
    halt = true;
    watch.join();
    if (cancel && cancel->load()) return stop("stopped");
    if (!status) return std::unexpected(status.error());
    if (!stopped_early) {
        if (!status->ok()) return stop(std::format("ffmpeg could not copy the video out of {}", py::basename(path)));
        dr_split_end(split.get());
        drain();
    }
    if (!problem.empty()) return stop(problem);
    if (stray > 0 && !stopped_early) return stop(std::format("{} bytes of the video stream belong to no frame", stray));
    return count;
}

struct Closer {
    void operator()(std::FILE *f) const { std::fclose(f); }
};

} // namespace

Result<Outcome> replace(const Request &request, const Report &report, const Progress &progress,
                        const std::atomic<bool> *cancel) {
    const auto say = [&](const std::string &what, int percent) {
        if (progress) progress(what, percent);
    };
    if (!report.ready) return stop("The checks before did not pass: nothing is made.");
    const FileInfo &m = report.main;
    // the scenes in the order they come in the main file
    struct Piece {
        const FileInfo *file;
        std::size_t S, E, R0, R1; // main's frames [S, E) are the file's [R0, R1)
    };
    std::vector<Piece> pieces;
    for (const Placed &p : report.parts)
        pieces.push_back({&p.replacement, static_cast<std::size_t>(p.main_first), static_cast<std::size_t>(p.main_end),
                          static_cast<std::size_t>(p.replacement_first), static_cast<std::size_t>(p.replacement_end)});
    std::sort(pieces.begin(), pieces.end(), [](const Piece &a, const Piece &b) { return a.S < b.S; });
    std::size_t put_in = 0;
    for (const Piece &p : pieces) put_in += p.E - p.S;
    const std::size_t total = m.shown_ms.size();

    Outcome outcome;
    const std::string stem = py::splitext(py::basename(m.path)).first;
    // The new file is written and checked in the tool's temp folder, and only
    // a file that passed everything is moved to its place beside the main file.
    const std::string destination = py::join(py::dirname(m.path), stem + request.suffix + ".mkv");
    if (request.suffix.empty() || destination == m.path)
        return stop("The new file needs a name of its own: give a suffix.");
    std::error_code exists_error;
    if (std::filesystem::exists(std::filesystem::symlink_status(destination, exists_error)))
        return stop(std::format("{} is already there; it is not written over.", py::basename(destination)));
    // (under the name it will have: what is in the temp folder says what it is)
    const std::string output = py::join(request.temp_folder, py::basename(destination));
    std::remove(output.c_str());
    if (auto made = make_folder(request.temp_folder); !made) return std::unexpected(made.error());
    const std::string joined = py::join(request.temp_folder, "joined.h264"),
                      times = py::join(request.temp_folder, "times.txt");
    std::vector<std::string> work_files = {joined, times}; // everything written to the temp folder
    const auto tidy = [&] {
        for (const std::string &file : work_files) std::remove(file.c_str());
        // (VobSub is two files: the .idx mkvextract writes beside the .sub)
        for (const std::string &file : work_files)
            if (file.ends_with(".sub")) std::remove((file.substr(0, file.size() - 3) + "idx").c_str());
    };
    const auto work = [&](std::string name) {
        work_files.push_back(py::join(request.temp_folder, name));
        return work_files.back();
    };

    // ---- the cut: the main file's frames in order, and where a scene goes, the scene's instead ----
    std::vector<std::string> expected; // each frame's picture hash, in the order stored
    expected.reserve(total);
    {
        std::unique_ptr<std::FILE, Closer> out(std::fopen(joined.c_str(), "wb"));
        if (!out) return stop(std::format("cannot write {}", joined));
        bool write_failed = false;
        std::string join_problem;
        const auto keep = [&](const Unit &unit, bool first_of_part) {
            if (first_of_part && !(unit.key && has_settings(unit)))
                join_problem = "the first frame after a join is not a key frame that carries its decoder settings";
            if (std::fwrite(unit.data, 1, static_cast<std::size_t>(unit.size), out.get()) !=
                static_cast<std::size_t>(unit.size))
                write_failed = true;
            expected.push_back(picture_hash(unit));
            return !write_failed && join_problem.empty();
        };
        std::size_t next = 0; // the scene that comes next
        Result<std::size_t> scene = std::size_t{0};
        auto walked = walk_frames(m.path, cancel, [&](std::size_t i, const Unit &unit) {
            if (i % 1000 == 0)
                say("Cutting and joining the video", 2 + static_cast<int>(25 * i / std::max<std::size_t>(total, 1)));
            if (next < pieces.size() && i == pieces[next].S) {
                const Piece &p = pieces[next];
                scene = walk_frames(p.file->path, cancel, [&](std::size_t k, const Unit &other) {
                    if (k < p.R0) return true;
                    return keep(other, k == p.R0) && k + 1 < p.R1;
                });
                if (!scene) return false;
            }
            if (next < pieces.size() && i >= pieces[next].S) {
                if (i + 1 < pieces[next].E) return !write_failed && join_problem.empty();
                next++; // this was the last frame that is replaced
                return !write_failed && join_problem.empty();
            }
            return keep(unit, next > 0 && i == pieces[next - 1].E);
        });
        if (!scene) return tidy(), std::unexpected(scene.error());
        if (!walked) return tidy(), std::unexpected(walked.error());
        if (write_failed) return tidy(), stop(std::format("cannot write {} (is the disk full?)", joined));
        if (!join_problem.empty()) return tidy(), stop("The video cannot be joined: " + join_problem + ".");
        if (*walked != total)
            return tidy(),
                   stop(std::format("The frame cutter finds {} frames in the main file's video and the file lists {}.",
                                    *walked, total));
        if (expected.size() != total)
            return tidy(), stop(std::format("{} frames were written where {} were wanted.", expected.size(), total));
    }

    // ---- each frame's time is the main file's ----
    {
        std::unique_ptr<std::FILE, Closer> out(std::fopen(times.c_str(), "wb"));
        if (!out) return tidy(), stop(std::format("cannot write {}", times));
        std::fputs("# timestamp format v2\n", out.get());
        for (const std::int64_t ms : m.shown_ms) std::fprintf(out.get(), "%lld\n", static_cast<long long>(ms));
    }

    // ---- every other track, the chapters and the attachments taken out of the main file ----
    // The new file is built from files only: nothing is passed through from
    // the main file's container.
    say("Taking the other tracks out of the main file", 27);
    const TrackInfo *video = nullptr;
    std::vector<std::pair<const TrackInfo *, std::string>> taken; // a track and the file it is in
    {
        std::vector<std::string> extract = {"mkvextract", m.path, "tracks"};
        for (const TrackInfo &t : m.tracks) {
            if (t.id == m.video_track) {
                video = &t;
                continue;
            }
            const auto extension = extension_for(t);
            if (!extension)
                return tidy(), stop(std::format("Track {} ({}) cannot be taken out as a file.", t.id, t.codec_id));
            taken.emplace_back(&t, work(std::format("track_{}.{}", t.id, *extension)));
            extract.push_back(std::format("{}:{}", t.id, taken.back().second));
        }
        if (!video) return tidy(), stop("The main file's video track is not in its list of tracks.");
        if (!taken.empty()) {
            const Captured done = run_capture(extract, cancel);
            if (cancel && cancel->load()) return tidy(), stop("stopped");
            if (!done.ok) return tidy(), stop("mkvextract could not take the tracks out: " + py::strip(done.out));
            for (const auto &[track, file] : taken)
                if (!py::getsize(file))
                    return tidy(),
                           stop(std::format("mkvextract wrote nothing for track {} ({}).", track->id, track->codec_id));
        }
    }
    std::string chapters_file;
    if (const Captured xml = run_capture({"mkvextract", m.path, "chapters"}, cancel);
        xml.ok && !py::is_blank(xml.out)) {
        chapters_file = work("chapters.xml");
        std::unique_ptr<std::FILE, Closer> out(std::fopen(chapters_file.c_str(), "wb"));
        if (!out || std::fwrite(xml.out.data(), 1, xml.out.size(), out.get()) != xml.out.size())
            return tidy(), stop(std::format("cannot write {}", chapters_file));
    }
    std::vector<std::string> attached;
    if (!m.attachments.empty()) {
        std::vector<std::string> extract = {"mkvextract", m.path, "attachments"};
        for (const Attachment &a : m.attachments) {
            attached.push_back(work(std::format("attachment_{}", a.id)));
            extract.push_back(std::format("{}:{}", a.id, attached.back()));
        }
        const Captured done = run_capture(extract, cancel);
        if (!done.ok) return tidy(), stop("mkvextract could not take the attachments out: " + py::strip(done.out));
    }

    // ---- the mux: mkvmerge builds the new file from the joined video and those files ----
    say("Writing the new file", 32);
    // A track is given what the main file states of it, and only that: a
    // flag the main file does not state is not stated here either.
    const auto described = [&](std::vector<std::string> &to, const TrackInfo &t) {
        const json stated = json::parse(t.properties, nullptr, false);
        to.insert(to.end(), {"--language", "0:" + (t.language_ietf.empty() ? t.language : t.language_ietf),
                             "--track-name", "0:" + t.name, "--compression", t.zlib ? "0:zlib" : "0:none"});
        const std::pair<const char *, const char *> flags[] = {
            {"default_track", "--default-track-flag"},          {"forced_track", "--forced-display-flag"},
            {"enabled_track", "--track-enabled-flag"},          {"flag_hearing_impaired", "--hearing-impaired-flag"},
            {"flag_visual_impaired", "--visual-impaired-flag"}, {"flag_original", "--original-flag"},
            {"flag_commentary", "--commentary-flag"},           {"flag_text_descriptions", "--text-descriptions-flag"}};
        for (const auto &[key, option] : flags)
            if (stated.is_object() && stated.contains(key) && stated[key].is_boolean())
                to.insert(to.end(), {option, stated[key].get<bool>() ? "0:yes" : "0:no"});
        // how the picture is to be shown, where the main file says
        const std::pair<const char *, const char *> numbers[] = {
            {"color_range", "--color-range"},
            {"color_matrix_coefficients", "--color-matrix-coefficients"},
            {"color_primaries", "--color-primaries"},
            {"color_transfer_characteristics", "--color-transfer-characteristics"},
            {"stereo_mode", "--stereo-mode"}};
        for (const auto &[key, option] : numbers)
            if (stated.is_object() && stated.contains(key) && stated[key].is_number_integer())
                to.insert(to.end(), {option, std::format("0:{}", stated[key].get<std::int64_t>())});
        if (t.type == "video" && stated.is_object() && stated.contains("display_dimensions") &&
            stated["display_dimensions"].is_string())
            to.insert(to.end(), {"--display-dimensions", "0:" + stated["display_dimensions"].get<std::string>()});
    };
    // the tracks in the main file's order: the joined video is file 0, the others follow as taken
    std::string order;
    for (const TrackInfo &t : m.tracks) {
        std::size_t file = 0;
        for (std::size_t i = 0; i < taken.size(); i++)
            if (taken[i].first == &t) file = i + 1;
        order += std::format("{}{}:0", order.empty() ? "" : ",", file);
    }
    std::vector<std::string> mux = {"mkvmerge", "-o", output, "--track-order", order};
    if (!m.title.empty()) mux.insert(mux.end(), {"--title", m.title});
    described(mux, *video);
    mux.insert(mux.end(), {"--default-duration", std::format("0:{}ns", m.frame_duration_ns), "--timestamps",
                           "0:" + times, joined});
    for (const auto &[track, file] : taken) {
        described(mux, *track);
        // A sound track that starts late in the main file starts as late here.
        // (A subtitle file carries its own times.)
        if (track->type == "audio" && track->start_ns != 0)
            mux.insert(
                mux.end(),
                {"--sync", std::format("0:{}", py::round_half_even(static_cast<double>(track->start_ns) / 1e6))});
        mux.push_back(file);
    }
    if (!chapters_file.empty()) mux.insert(mux.end(), {"--chapters", chapters_file});
    for (std::size_t i = 0; i < attached.size(); i++) {
        const Attachment &a = m.attachments[i];
        mux.insert(mux.end(), {"--attachment-name", a.name, "--attachment-mime-type", a.content_type});
        if (!a.description.empty()) mux.insert(mux.end(), {"--attachment-description", a.description});
        mux.insert(mux.end(), {"--attach-file", attached[i]});
    }
    // mkvmerge is given its options as a file (a JSON list, one entry an
    // argument), as Video-Sync-GUI gives them: no limit on their length, and
    // what was asked of it is on record in the log.
    const std::string options_file = work("mux_options.json");
    {
        const std::string text = json(std::vector<std::string>(mux.begin() + 1, mux.end())).dump(2);
        std::unique_ptr<std::FILE, Closer> out(std::fopen(options_file.c_str(), "wb"));
        if (!out || std::fwrite(text.data(), 1, text.size(), out.get()) != text.size())
            return tidy(), stop(std::format("cannot write {}", options_file));
        log_app("Segment Replacer: mkvmerge @{} with these options:\n{}", options_file, text);
    }
    const Captured muxed = run_capture({"mkvmerge", "@" + options_file}, cancel);
    tidy();
    const auto reject = [&](std::string name, std::string text) {
        std::remove(output.c_str());
        outcome.findings.push_back({std::move(name), Verdict::Fail, std::move(text) + " The new file was removed."});
        outcome.ok = false;
        return outcome;
    };
    if (cancel && cancel->load()) {
        std::remove(output.c_str());
        return stop("stopped");
    }
    // mkvmerge ends with 1 when it has warnings, 2 on an error
    if (!muxed.started || !py::getsize(output))
        return reject("Writing", "mkvmerge did not write the file: " + py::strip(muxed.out));
    if (!muxed.ok)
        outcome.findings.push_back(
            {"Writing", Verdict::Note, "mkvmerge had something to say: " + py::strip(muxed.out)});
    // Given each frame's time, mkvmerge works the track's frame duration out
    // of those (rounded) times and writes 42 ms for 41.708: the header is set
    // to the main file's own figure.
    const Captured header = run_capture(
        {"mkvpropedit", output, "--edit", "track:v1", "--set", std::format("default-duration={}", m.frame_duration_ns)},
        cancel);
    if (!header.ok)
        return reject("Writing",
                      "mkvpropedit could not set the video track's frame duration: " + py::strip(header.out));

    // ---- the new file held against its sources ----
    say("Checking the new file: its frames' times", 45);
    const auto made = probe(output, cancel);
    if (!made) return reject("Reading back", made.error().text);
    if (made->shown_ms.size() != total)
        return reject("Frame count",
                      std::format("The new file has {} frames, the main file {}.", made->shown_ms.size(), total));
    if (made->shown_ms != m.shown_ms) {
        std::size_t at = 0;
        while (made->shown_ms[at] == m.shown_ms[at]) at++;
        return reject("Frame times",
                      std::format("Frame {} is shown at {} ms in the new file and at {} ms in the main file.", at,
                                  made->shown_ms[at], m.shown_ms[at]));
    }
    outcome.findings.push_back(
        {"Frame count and times", Verdict::Pass,
         std::format("{} frames, each shown at the time the main file shows its frame.", total)});
    // every track says of itself what the main file's says, and starts when it starts there
    if (made->tracks.size() != m.tracks.size())
        return reject("Track details", std::format("The new file has {} tracks, the main file {}.", made->tracks.size(),
                                                   m.tracks.size()));
    for (std::size_t i = 0; i < m.tracks.size(); i++)
        if (!(made->tracks[i] == m.tracks[i])) {
            // which of the things stated differ
            const json was = json::parse(m.tracks[i].properties, nullptr, false),
                       is = json::parse(made->tracks[i].properties, nullptr, false);
            std::string differing;
            if (was.is_object() && is.is_object()) {
                json keys = was;
                keys.update(is);
                for (const auto &[key, unused] : keys.items()) {
                    const std::string a = was.contains(key) ? was[key].dump() : "(not stated)",
                                      b = is.contains(key) ? is[key].dump() : "(not stated)";
                    if (a != b)
                        differing += std::format("{}{}: {} in the main file, {} in the new file",
                                                 differing.empty() ? "" : "; ", key, a, b);
                }
            }
            return reject("Track details",
                          std::format("Track {} ({}) is described differently in the new file: {}.", m.tracks[i].id,
                                      m.tracks[i].type, differing.empty() ? "its kind" : differing));
        }
    if (made->title != m.title) return reject("Track details", "The new file's title is not the main file's.");
    if (made->frame_duration_ns != m.frame_duration_ns || made->width != m.width || made->height != m.height ||
        made->codec_id != m.codec_id || made->language != m.language || made->track_name != m.track_name ||
        made->other_tracks.size() != m.other_tracks.size())
        return reject(
            "Track details",
            std::format(
                "The new file's video track is described differently from the main file's ({} ns a frame against {}, "
                "{}x{} against {}x{}, language {} against {}).",
                made->frame_duration_ns, m.frame_duration_ns, made->width, made->height, m.width, m.height,
                made->language, m.language));
    outcome.findings.push_back(
        {"Track details", Verdict::Pass,
         std::format("All {} tracks state of themselves exactly what the main file's state (codec, language, name, "
                     "flags, shape, first packet's time, everything else it lists); the video track states the main "
                     "file's own frame duration ({} ns).",
                     m.tracks.size(), m.frame_duration_ns)});

    say("Checking the new file: every frame's picture data", 55);
    std::size_t wrong = total, checked = 0;
    auto reread = walk_frames(output, cancel, [&](std::size_t i, const Unit &unit) {
        if (i < total && picture_hash(unit) != expected[i] && wrong == total) wrong = i;
        checked++;
        return true;
    });
    if (!reread) return reject("Reading back", reread.error().text);
    if (checked != total || wrong != total)
        return reject("Picture data", wrong != total
                                          ? std::format("Stored frame {} is not the data that was put in.", wrong)
                                          : std::format("{} frames were read back, {} were put in.", checked, total));
    outcome.findings.push_back({"Picture data", Verdict::Pass,
                                std::format("Every frame's picture data is its source's, bit for bit: {} frames of the "
                                            "main file and {} of the scene(s) put in.",
                                            total - put_in, put_in)});

    say("Checking the new file: the other tracks", 65);
    const auto others = [&](const std::string &path) {
        return run_capture({ours("ffmpeg"), "-nostdin", "-v", "error", "-i", path, "-map", "0", "-map", "-0:v", "-c",
                            "copy", "-f", "streamhash", "-hash", "md5", "-"},
                           cancel);
    };
    if (!m.other_tracks.empty()) {
        const Captured before = others(m.path), after = others(output);
        if (!before.ok || !after.ok || before.out != after.out || py::is_blank(before.out))
            return reject("Other tracks", "The audio or subtitle tracks are not the main file's, bit for bit.");
        outcome.findings.push_back(
            {"Other tracks", Verdict::Pass,
             std::format("All {} other track(s) hold the main file's data, bit for bit.", m.other_tracks.size())});

        // ... and every packet of each is at the time it has in the main file
        // (a delay kept, nothing drifting): mkvextract's list of times, of both.
        say("Checking the new file: the other tracks' times", 68);
        const auto times_of = [&](const std::string &path, const char *tag) -> std::optional<std::vector<std::string>> {
            std::vector<std::string> args = {"mkvextract", path, "timestamps_v2"}, files, texts;
            for (const std::int64_t id : m.other_tracks) {
                files.push_back(work(std::format("times_{}_{}.txt", tag, id)));
                args.push_back(std::format("{}:{}", id, files.back()));
            }
            const Captured done = run_capture(args, cancel);
            for (const std::string &file : files) {
                std::unique_ptr<std::FILE, Closer> in(std::fopen(file.c_str(), "rb"));
                std::string text;
                char block[65536];
                for (std::size_t n; in && (n = std::fread(block, 1, sizeof block, in.get())) > 0;)
                    text.append(block, n);
                std::remove(file.c_str());
                if (!done.ok || text.empty()) return std::nullopt;
                texts.push_back(std::move(text));
            }
            return texts;
        };
        const auto was = times_of(m.path, "main"), is = times_of(output, "new");
        if (!was || !is)
            return reject("Other tracks' times", "The packet times of the other tracks could not be read.");
        std::size_t packets = 0;
        for (std::size_t i = 0; i < was->size(); i++) {
            const std::vector<std::string> a = py::splitlines((*was)[i]), b = py::splitlines((*is)[i]);
            std::size_t at = 0;
            while (at < a.size() && at < b.size() && a[at] == b[at]) at++;
            if (at < a.size() || at < b.size())
                return reject(
                    "Other tracks' times",
                    std::format("Track {}: packet {} is at {} ms in the main file and at {} ms in the new file "
                                "({} packets against {}).",
                                m.other_tracks[i], at, at < a.size() ? a[at] : "(none)",
                                at < b.size() ? b[at] : "(none)", a.size() - 1, b.size() - 1));
            packets += a.size() - 1;
        }
        outcome.findings.push_back(
            {"Other tracks' times", Verdict::Pass,
             std::format(
                 "Every one of the {} packets of the other track(s) is at the very time it has in the main file.",
                 packets)});
    }
    // the attachments
    if (made->attachments.size() != m.attachments.size())
        return reject("Attachments", std::format("The new file has {} attachments, the main file {}.",
                                                 made->attachments.size(), m.attachments.size()));
    for (std::size_t i = 0; i < m.attachments.size(); i++)
        if (made->attachments[i].name != m.attachments[i].name || made->attachments[i].size != m.attachments[i].size ||
            made->attachments[i].content_type != m.attachments[i].content_type)
            return reject("Attachments",
                          std::format("Attachment \"{}\" is not the main file's.", m.attachments[i].name));
    if (!m.attachments.empty())
        outcome.findings.push_back(
            {"Attachments", Verdict::Pass,
             std::format("The {} attachment(s) are the main file's (name, kind and size).", m.attachments.size())});
    const Captured ch_before = run_capture({"mkvextract", m.path, "chapters", "--simple"}, cancel),
                   ch_after = run_capture({"mkvextract", output, "chapters", "--simple"}, cancel);
    if (ch_before.out != ch_after.out) return reject("Chapters", "The chapters are not the main file's.");
    outcome.findings.push_back(
        {"Chapters", Verdict::Pass, std::format("The {} chapters are the main file's.", m.chapters.size())});

    if (request.decode_check) {
        // every frame decoded: the pictures a player will show
        const auto pictures = [&](const std::string &path, const char *what, int percent) {
            say(std::format("Checking the new file: decoding {}", what), percent);
            std::vector<std::string> hashes;
            const Captured decoded = run_capture({ours("ffmpeg"), "-nostdin", "-v", "error", "-i", path, "-map",
                                                  "0:v:0", "-fps_mode", "passthrough", "-f", "framemd5", "-"},
                                                 cancel);
            std::size_t at = 0;
            while (at < decoded.out.size()) {
                std::size_t end = decoded.out.find('\n', at);
                if (end == std::string::npos) end = decoded.out.size();
                const std::string_view line = std::string_view(decoded.out).substr(at, end - at);
                at = end + 1;
                if (line.empty() || line.front() == '#') continue;
                hashes.emplace_back(py::strip(line.substr(line.rfind(',') + 1)));
            }
            return hashes;
        };
        std::vector<std::string> want = pictures(m.path, "the main file", 70);
        bool all = want.size() == total;
        for (const Piece &p : pieces) {
            const std::vector<std::string> of_scene = pictures(p.file->path, "a scene", 82);
            all = all && of_scene.size() == p.file->shown_ms.size();
            for (std::size_t i = p.S; all && i < p.E; i++) want[i] = of_scene[p.R0 + (i - p.S)];
        }
        const std::vector<std::string> of_new = pictures(output, "the new file", 88);
        if (cancel && cancel->load()) {
            std::remove(output.c_str());
            return stop("stopped");
        }
        if (!all || of_new.size() != total) return reject("Decoded pictures", "Not every frame could be decoded.");
        for (std::size_t i = 0; i < total; i++)
            if (of_new[i] != want[i])
                return reject("Decoded pictures",
                              std::format("Frame {} decodes to another picture than its source's.", i));
        outcome.findings.push_back(
            {"Decoded pictures", Verdict::Pass,
             std::format("All {} frames decode to the very pictures their sources decode to.", total)});
    }

    // ---- passed everything: to its place beside the main file ----
    say("Moving the new file to its place", 97);
    {
        namespace fs = std::filesystem;
        std::error_code problem;
        const auto size = fs::file_size(output, problem);
        if (fs::exists(fs::symlink_status(destination, problem)))
            return reject("Moving",
                          std::format("{} appeared meanwhile; it is not written over.", py::basename(destination)));
        fs::rename(output, destination, problem);
        if (problem) {
            // another disk: copied, the copy's size checked, then the work file removed
            problem.clear();
            fs::copy_file(output, destination, fs::copy_options::none, problem);
            std::error_code size_problem;
            if (problem || fs::file_size(destination, size_problem) != size || size_problem) {
                std::error_code ignored;
                fs::remove(destination, ignored);
                return reject("Moving",
                              std::format("The new file could not be put in {}: {}.", py::dirname(destination),
                                          problem ? problem.message() : "the copy is not whole"));
            }
            fs::remove(output, problem);
        }
        outcome.findings.push_back({"Moved", Verdict::Pass,
                                    std::format("Made and checked in the app's temp folder, then put in place as {}.",
                                                py::basename(destination))});
    }
    outcome.output = destination;
    outcome.ok = true;
    say("Done", 100);
    return outcome;
}

} // namespace rtk::segment_replacer
