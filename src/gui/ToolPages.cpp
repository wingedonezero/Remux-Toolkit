#include "ToolPages.h"

#include <array>

#include "tools/crc_tool/CrcToolPage.h"
#include "tools/media_comparator/MediaComparatorPage.h"
#include "tools/mkv_lossless_keeper/MkvLosslessKeeperPage.h"
#include "tools/mkv_splitter/MkvSplitterPage.h"
#include "tools/tmm_cleaner/TmmCleanerPage.h"

namespace {

struct Maker {
    std::string_view id;
    ToolPage *(*make)(const ToolContext &, QWidget *);
};

// One line per ported tool.
constexpr std::array<Maker, 5> kMakers = {{
    {"crc_tool", [](const ToolContext &c, QWidget *p) -> ToolPage * { return new CrcToolPage(c, p); }},
    {"media_comparator", [](const ToolContext &c, QWidget *p) -> ToolPage * { return new MediaComparatorPage(c, p); }},
    {"mkv_lossless_keeper",
     [](const ToolContext &c, QWidget *p) -> ToolPage * { return new MkvLosslessKeeperPage(c, p); }},
    {"mkv_splitter", [](const ToolContext &c, QWidget *p) -> ToolPage * { return new MkvSplitterPage(c, p); }},
    {"tmm_cleaner", [](const ToolContext &c, QWidget *p) -> ToolPage * { return new TmmCleanerPage(c, p); }},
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
