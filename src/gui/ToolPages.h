// Which tool has which page: the one place the window learns of a tool's
// page. A tool the list of tools has (app/catalog.h) and this has not is
// shown in the menu as not ported.

#ifndef RTK_GUI_TOOL_PAGES_H
#define RTK_GUI_TOOL_PAGES_H

#include <string_view>

#include "ToolPage.h"

// A new page of that tool, or nullptr when the tool has no page.
ToolPage *makeToolPage(const ToolContext &context, QWidget *parent);

// Whether the tool has a page.
bool hasToolPage(std::string_view id);

#endif
