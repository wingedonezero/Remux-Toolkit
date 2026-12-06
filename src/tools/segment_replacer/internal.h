// What the Segment Replacer's two halves share (check.cpp, replace.cpp).

#ifndef RTK_TOOLS_SEGMENT_REPLACER_INTERNAL_H
#define RTK_TOOLS_SEGMENT_REPLACER_INTERNAL_H

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tools/segment_replacer/segment_replacer.h"

namespace rtk::segment_replacer {

struct Captured {
    bool started = false; // the program could be run at all
    bool ok = false;      // and ended well
    std::string out, err;
};
// Runs a program and keeps what it prints; on_bytes: standard output handed over as it comes instead.
Captured run_capture(const std::vector<std::string> &argv, const std::atomic<bool> *cancel,
                     const std::function<void(std::string_view)> &on_bytes = {});

// The file extension mkvextract's output of a track is given, by its codec
// (Video-Sync-GUI's table); nothing for a track that cannot be taken out as
// a file mkvmerge reads back.
std::optional<std::string> extension_for(const TrackInfo &track);

// The full path of our ffmpeg or ffprobe.
std::string ours(std::string_view program);

} // namespace rtk::segment_replacer

#endif
