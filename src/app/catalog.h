// The tools of the toolkit: every tool the Python app has, in its menu's
// order, and whether it is in the native app yet. The window's Tools menu,
// `rtk tools` and docs/TOOLS.md all say the same thing; this list is where
// it is decided. A tool is ported when its code is in src/tools/<id>/, its
// page in src/gui/tools/<id>/, and it is checked against the Python app.

#ifndef RTK_APP_CATALOG_H
#define RTK_APP_CATALOG_H

#include <span>
#include <string_view>

namespace rtk {

struct ToolInfo {
    std::string_view id;    // the Python app's folder name: its settings file, its temp folder
    std::string_view title; // as the Python app's Tools menu has it
    std::string_view tab;   // the title of its tab
    bool ported = false;
};

std::span<const ToolInfo> tools();

// The tool of that id, or nullptr.
const ToolInfo *find_tool(std::string_view id);

} // namespace rtk

#endif
