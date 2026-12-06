// The programs the tools run, and where each is taken from:
//
//   ffmpeg, ffprobe        ours, built from libs/ffmpeg and shipped next to
//                          the app. Never the machine's own: a tool's result
//                          must not depend on which FFmpeg is installed.
//   mkvmerge, mkvextract,  the installed MKVToolNix, found on PATH.
//   mkvpropedit

#ifndef RTK_MEDIA_TOOLS_H
#define RTK_MEDIA_TOOLS_H

#include <string>
#include <string_view>

#include "base/error.h"

namespace rtk::media {

// The full path of our own program of that name ("ffmpeg", "ffprobe"), or an
// error when it is not next to the app.
Result<std::string> our_program(std::string_view name);

// The full path of an installed program ("mkvmerge"), or an error when PATH
// has none.
Result<std::string> installed_program(std::string_view name);

} // namespace rtk::media

#endif
