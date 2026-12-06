#include "app/catalog.h"

#include <array>

namespace rtk {

namespace {

// The Python app's menu, top to bottom (python/remux_toolkit/gui/main_window.py),
// then the tools the Python app never had.
constexpr std::array<ToolInfo, 21> kTools = {{
    {"silence_checker", "Leading Silence Checker", "Leading Silence Checker", false},
    {"media_comparator", "Media Comparator", "Media Comparator", true},
    {"video_renamer", "Video Episode Renamer", "Video Episode Renamer", false},
    {"mkv_splitter", "MKV Episode Splitter", "MKV Episode Splitter", true},
    {"makemkvcon_gui", "MakeMKVCon GUI", "MakeMKVCon GUI", false},
    {"ifo_reader", "IFO Reader", "IFO Reader", false},
    {"video_ab_comparator", "Video A/B Comparator", "Video A/B Comparator", false},
    {"delay_inspector", "Delay Inspector", "Delay Inspector", false},
    {"contact_sheet_maker", "Contact Sheet Maker", "Contact Sheet Maker", false},
    {"telecine_detector", "Telecine Detector", "Telecine Detector", false},
    {"media_info", "Media Info", "Media Info", false},
    {"mkv_combiner", "MKV Combiner", "MKV Combiner", false},
    {"video_sync", "Video Sync (Audio Alignment)", "Video Sync", false},
    {"audio_comparison_analysis", "Audio Comparison Analysis", "Audio Comparison Analysis", false},
    {"audio_authenticity", "Audio Authenticity & Provenance", "Audio Authenticity", false},
    {"ffmpeg_dvd_gui", "FFmpeg DVD Remuxer", "FFmpeg DVD Remuxer", false},
    {"video_source_analyzer", "Video Source Analyzer", "Video Source Analyzer", false},
    {"crc_tool", "CRC/MD5 Integrity Tool", "CRC/MD5 Integrity Tool", true},
    {"tmm_cleaner", "TMM Cleaner", "TMM Cleaner", true},
    {"mkv_lossless_keeper", "MKV Lossless Keeper", "MKV Lossless Keeper", true},
    {"segment_replacer", "Segment Replacer", "Segment Replacer", true},
}};

} // namespace

std::span<const ToolInfo> tools() {
    return kTools;
}

const ToolInfo *find_tool(std::string_view id) {
    for (const ToolInfo &tool : kTools)
        if (tool.id == id) return &tool;
    return nullptr;
}

} // namespace rtk
