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

// A track as the file describes it: what the new file's track must say too.
struct TrackInfo {
    std::int64_t id = 0;
    std::string type;     // "video", "audio", "subtitles"
    std::string codec_id; // "A_PCM/INT/LIT"
    std::string language, language_ietf, name;
    bool is_default = true, forced = false, enabled = true;
    bool hearing_impaired = false, visual_impaired = false, original = false, commentary = false,
         text_descriptions = false;
    bool zlib = false;         // stored compressed (subtitles, as a rule)
    std::int64_t start_ns = 0; // when its first packet is (a delay, when it is not 0)
    std::string shape;         // audio: channels, sample rate, bits; video: size
    // Everything the file states of the track (mkvmerge -J's properties, as
    // JSON), but what a new file has of its own: its ids, mkvmerge's
    // statistics, and a video track's decoder settings as the container
    // stores them (they are in the stream, and checked there).
    std::string properties;
    bool operator==(const TrackInfo &) const = default;
};
struct Attachment {
    std::int64_t id = 0, size = 0;
    std::string name, content_type, description;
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
    std::vector<TrackInfo> tracks;          // every track, the video too, in the file's order
    std::vector<Attachment> attachments;
    std::string title;
    bool has_tags = false; // tags of the file's or a track's own (not the statistics mkvmerge writes)
    std::vector<Chapter> chapters;
    // every video frame: when it is shown (ms) and whether it is a key frame,
    // in the order shown and in the order stored
    std::vector<std::int64_t> shown_ms;
    std::vector<bool> shown_key;
    std::vector<std::int64_t> stored_ms;
};
Result<FileInfo> probe(const std::string &path, const std::atomic<bool> *cancel = nullptr);

// A scene to put in: a file, or some of its chapters.
struct Part {
    std::string file;
    // Where it is looked for: the main file's chapter (from 1), or 0: the whole of it. With a chapter given, the scene
    // has to cover everything the chapter shows.
    int chapter = 0;
    int use_first = 0, use_last = 0; // which of the scene file's chapters, from 1; 0: the whole file
    // The main file's own frames are kept before and after these times (ms); -1: the whole scene goes in. (For what is
    // not a credit: an episode's title over the scene's last seconds.)
    std::int64_t from_ms = -1, to_ms = -1;
};

struct Request {
    std::string main_file;
    std::vector<Part> parts;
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
    int clearest = 0;        // the frame of them that differs most: the one to look at
};

// One scene, and where it goes.
struct Placed {
    FileInfo replacement;
    // On the main file's timeline, from the scene's first picture to its last (and the black after it, where the main
    // file has credits over black).
    int main_first = 0, main_end = 0;               // the frames replaced: first, and one past the last
    int replacement_first = 0, replacement_end = 0; // the frames put in their place
    std::vector<Finding> findings;
    std::vector<Stretch> differing;
    int frames_alike = 0; // frames of the piece that are the same picture in both
    bool ready = false;   // nothing failed
};

struct Report {
    FileInfo main;
    std::vector<Finding> findings; // of the main file, and of the parts together
    std::vector<Placed> parts;     // as they were asked for
    bool ready = false;            // nothing failed at all: the new file can be made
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
