#include "ToolPages.h"

#include <array>

#include "tools/audio_comparison_analysis/AudioComparisonPage.h"
#include "tools/crc_tool/CrcToolPage.h"
#include "tools/media_comparator/MediaComparatorPage.h"
#include "tools/mkv_lossless_keeper/MkvLosslessKeeperPage.h"
#include "tools/mkv_splitter/MkvSplitterPage.h"
#include "tools/segment_replacer/SegmentReplacerPage.h"
#include "tools/tmm_cleaner/TmmCleanerPage.h"
#include "tools/video_renamer/VideoRenamerPage.h"

namespace {

struct Maker {
    std::string_view id;
    ToolPage *(*make)(const ToolContext &, QWidget *);
};

// One line per ported tool.
constexpr std::array<Maker, 8> kMakers = {{
    {"audio_comparison_analysis",
     [](const ToolContext &c, QWidget *p) -> ToolPage * { return new AudioComparisonPage(c, p); }},
    {"crc_tool", [](const ToolContext &c, QWidget *p) -> ToolPage * { return new CrcToolPage(c, p); }},
    {"media_comparator", [](const ToolContext &c, QWidget *p) -> ToolPage * { return new MediaComparatorPage(c, p); }},
    {"mkv_lossless_keeper",
     [](const ToolContext &c, QWidget *p) -> ToolPage * { return new MkvLosslessKeeperPage(c, p); }},
    {"mkv_splitter", [](const ToolContext &c, QWidget *p) -> ToolPage * { return new MkvSplitterPage(c, p); }},
    {"segment_replacer", [](const ToolContext &c, QWidget *p) -> ToolPage * { return new SegmentReplacerPage(c, p); }},
    {"tmm_cleaner", [](const ToolContext &c, QWidget *p) -> ToolPage * { return new TmmCleanerPage(c, p); }},
    {"video_renamer", [](const ToolContext &c, QWidget *p) -> ToolPage * { return new VideoRenamerPage(c, p); }},
}};

} // namespace

ToolPage *makeToolPage(const ToolContext &context, QWidget *parent) {
    for (const Maker &maker : kMakers)
        if (maker.id == context.tool->id) return maker.make(context, parent);
    return nullptr;
}

bool hasToolPage(std::string_view id) {
    for (const Maker &maker : kMakers)
        if (maker.id == id) return true;
    return false;
}
