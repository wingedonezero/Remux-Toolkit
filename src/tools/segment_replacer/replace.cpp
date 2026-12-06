// The replacement itself and the checks after it (segment_replacer.h): the
// video streams cut into frames by Disc-Remuxer's frame cutter, the frames
// wanted written one after the other, the result muxed with the main file's
// other tracks, and the new file held against its sources.

#include <atomic>
#include <cstdio>
#include <format>
#include <memory>
#include <thread>

#include <unistd.h>

#include <json.hpp>
#include <parse/split.h>

#include "base/folders.h"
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
    const FileInfo &m = report.main, &r = report.replacement;
    const auto S = static_cast<std::size_t>(report.main_first), E = static_cast<std::size_t>(report.main_end);
    const auto R0 = static_cast<std::size_t>(report.replacement_first),
               R1 = static_cast<std::size_t>(report.replacement_end);
    const std::size_t total = m.shown_ms.size();

    Outcome outcome;
    const std::string stem = py::splitext(py::basename(m.path)).first;
    const std::string output = py::join(py::dirname(m.path), stem + request.suffix + ".mkv");
    if (request.suffix.empty() || output == m.path) return stop("The new file needs a name of its own: give a suffix.");
    if (py::getsize(output) || py::islink(output))
        return stop(std::format("{} is already there; it is not written over.", py::basename(output)));
    if (auto made = make_folder(request.temp_folder); !made) return std::unexpected(made.error());
    const std::string joined = py::join(request.temp_folder, "joined.h264"),
                      times = py::join(request.temp_folder, "times.txt");
    const auto tidy = [&] {
        std::remove(joined.c_str());
        std::remove(times.c_str());
    };

    // ---- the cut: main up to the piece, the replacement, main after the piece ----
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
        say("Cutting: the main file up to the piece", 2);
        auto head = walk_frames(m.path, cancel, [&](std::size_t i, const Unit &unit) {
            return i < S ? keep(unit, false) && i + 1 < S : false;
        });
        if (!head) return tidy(), std::unexpected(head.error());
        say("Cutting: the replacement", 15);
        auto middle = walk_frames(r.path, cancel, [&](std::size_t i, const Unit &unit) {
            if (i < R0) return true;
            return keep(unit, i == R0) && i + 1 < R1;
        });
        if (!middle) return tidy(), std::unexpected(middle.error());
        say("Cutting: the main file after the piece", 22);
        auto tail = walk_frames(m.path, cancel,
                                [&](std::size_t i, const Unit &unit) { return i < E ? true : keep(unit, i == E); });
        if (!tail) return tidy(), std::unexpected(tail.error());
        if (write_failed) return tidy(), stop(std::format("cannot write {} (is the disk full?)", joined));
        if (!join_problem.empty()) return tidy(), stop("The video cannot be joined: " + join_problem + ".");
        if (*tail != total)
            return tidy(),
                   stop(std::format("The frame cutter finds {} frames in the main file's video and the file lists {}.",
                                    *tail, total));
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

    // ---- the mux: mkvmerge takes the joined video and the main file's other tracks ----
    say("Writing the new file", 30);
    std::string order = "1:0";
    for (const std::int64_t id : m.other_tracks) order += std::format(",0:{}", id);
    std::vector<std::string> mux = {"mkvmerge", "-o",   output,       "--track-order",  order,
                                    "-D",       m.path, "--language", "0:" + m.language};
    if (!m.track_name.empty()) mux.insert(mux.end(), {"--track-name", "0:" + m.track_name});
    mux.insert(mux.end(), {"--default-duration", std::format("0:{}ns", m.frame_duration_ns), "--timestamps",
                           "0:" + times, joined});
    const Captured muxed = run_capture(mux, cancel);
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
    // the video track says of itself what the main file's says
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
         std::format("The video track states the main file's own frame duration ({} ns), size, language and name.",
                     m.frame_duration_ns)});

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
                                            "main file, {} of the replacement, {} of "
                                            "the main file.",
                                            S, R1 - R0, total - E)});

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
             std::format("All {} other track(s) are the main file's, bit for bit (they were never cut).",
                         m.other_tracks.size())});
    }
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
        const std::vector<std::string> of_main = pictures(m.path, "the main file", 70),
                                       of_repl = pictures(r.path, "the replacement", 82),
                                       of_new = pictures(output, "the new file", 88);
        if (cancel && cancel->load()) {
            std::remove(output.c_str());
            return stop("stopped");
        }
        if (of_new.size() != total || of_main.size() != total || of_repl.size() != r.shown_ms.size())
            return reject("Decoded pictures", "Not every frame could be decoded.");
        for (std::size_t i = 0; i < total; i++) {
            const std::string &want = i >= S && i < E ? of_repl[R0 + (i - S)] : of_main[i];
            if (of_new[i] != want)
                return reject("Decoded pictures",
                              std::format("Frame {} decodes to another picture than its source's.", i));
        }
        outcome.findings.push_back(
            {"Decoded pictures", Verdict::Pass,
             std::format("All {} frames decode to the very pictures their sources decode to.", total)});
    }

    outcome.output = output;
    outcome.ok = true;
    say("Done", 100);
    return outcome;
}

} // namespace rtk::segment_replacer
