// The Segment Replacer: a stretch of a file's video (one of its chapters)
// replaced by the same stretch from another file, frame for frame. Made for
// a creditless ending that a disc carries as a little title of its own: the
// episode's ending chapter gets the clean pictures.
//
// Only video frames are swapped. The audio, the subtitles, the chapters and
// everything else are the main file's, whole and never cut, so there is no
// join in the sound at all; and because the replacement has exactly as many
// frames as what it replaces, every frame after it stays where it was.
//
// Nothing is taken on trust:
//
//   before   the two stretches must be the same number of frames; their
//            pictures are compared at both joins (is the replacement's first
//            frame the main file's first frame of the chapter, or a frame or
//            more early or late? does it end on the same frame? has it black
//            frames the main file has not?) and all along the stretch (does
//            it keep in step?); and each cut must fall on a key frame with
//            nothing leaning across it.
//   the cut  is ours: the video streams are cut into frames by the frame
//            cutter of Disc-Remuxer (libs/discparse) and the frames wanted
//            are written out one after the other. mkvmerge only muxes: the
//            joined video, with each frame's time taken from the main file,
//            and the main file's other tracks.
//   after    the new file is read back: its frame count and every frame's
//            time must be the main file's, every frame's picture data the
//            data of the file it came from, and every other track and the
//            chapters the main file's, bit for bit. A file that fails is
//            removed.
//
// Work files (the joined video stream) go in the tool's own temp folder.

#ifndef RTK_TOOLS_SEGMENT_REPLACER_H
#define RTK_TOOLS_SEGMENT_REPLACER_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "base/error.h"

namespace rtk::segment_replacer {

struct Chapter {
    std::int64_t start_ns = 0;
    std::string name;
};

// What is read of a file before anything is decided.
struct FileInfo {
    std::string path;
    std::int64_t video_track = -1; // mkvmerge's track id
    std::string codec;             // "AVC/H.264/MPEG-4p10"
    std::string codec_id;          // "V_MPEG4/ISO/AVC"
    int width = 0, height = 0;
    std::int64_t frame_duration_ns = 0;
    bool duration_stated = true; // false: the track does not say, and it is worked out of the frames' times
    std::string language, track_name;
    std::string profile, pix_fmt, field_order;
    int level = 0;
    std::vector<std::int64_t> other_tracks; // every other track's id, in the file's order
    std::vector<Chapter> chapters;
    // every video frame: when it is shown (ms) and whether it is a key frame,
    // in the order shown and in the order stored
    std::vector<std::int64_t> shown_ms;
    std::vector<bool> shown_key;
    std::vector<std::int64_t> stored_ms;
};
Result<FileInfo> probe(const std::string &path, const std::atomic<bool> *cancel = nullptr);

struct Request {
    std::string main_file, replacement_file;
    int main_chapter = 1;                 // the chapter of the main file to replace, from 1
    int replacement_first = 1;            // the replacement's chapters to use, first to last, from 1
    int replacement_last = 1;             // (a replacement without chapters is used whole)
    std::string suffix = " (creditless)"; // the new file is "<main's name><suffix>.mkv", beside the main file
    bool decode_check = true;             // after: every frame decoded and compared too (some minutes)
    std::string temp_folder;              // where the joined video stream is written while it works
};

enum class Verdict { Pass, Note, Fail };

struct Finding {
    std::string name; // "Frame count", "Start of the piece", ...
    Verdict verdict = Verdict::Pass;
    std::string text; // what was found, in a sentence or a few
};

// A run of frames of the piece whose pictures are not the same in the two files (credits, usually).
struct Stretch {
    int first = 0, last = 0; // frames, counted from the piece's start
    double mean_db = 0;      // how alike, in dB (higher: more alike)
};

struct Report {
    FileInfo main, replacement;
    int main_first = 0, main_end = 0;               // the frames replaced: first, and one past the last
    int replacement_first = 0, replacement_end = 0; // the frames put in their place
    std::vector<Finding> findings;
    std::vector<Stretch> differing;
    int frames_alike = 0; // frames of the piece that are the same picture in both
    bool ready = false;   // nothing failed: the replacement can be made
};

using Progress = std::function<void(const std::string &what, int percent)>;

// Everything that is checked before. An error: a file could not be read at all.
Result<Report> check(const Request &request, const Progress &progress = {}, const std::atomic<bool> *cancel = nullptr);

struct Outcome {
    std::string output;            // the new file; empty when none was kept
    std::vector<Finding> findings; // the checks after
    bool ok = false;
};
// Makes the new file from a report that is ready, and checks it.
Result<Outcome> replace(const Request &request, const Report &report, const Progress &progress = {},
                        const std::atomic<bool> *cancel = nullptr);

// A frame as a small picture (RGB, width x height), to show beside another. Empty when it cannot be had.
std::vector<std::uint8_t> frame_picture(const FileInfo &file, int frame, int width, int height,
                                        const std::atomic<bool> *cancel = nullptr);

// "0:19:22.495", for a frame of a file.
std::string frame_time(const FileInfo &file, int frame);

} // namespace rtk::segment_replacer

#endif
