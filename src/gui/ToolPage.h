// A tool's page: what a tab of the window holds. One tool, one page; a page
// is made when its tab opens and deleted when the tab closes, and everything
// the tool holds (its worker thread, the programs it runs, its memory) goes
// with it. Nothing of a tool lives outside its page.
//
// What a page is given: its own settings file and its own temp folder, no
// other tool's.

#ifndef RTK_GUI_TOOL_PAGE_H
#define RTK_GUI_TOOL_PAGE_H

#include <string>

#include <QWidget>

#include "app/catalog.h"
#include "base/folders.h"

struct ToolContext {
    const rtk::ToolInfo *tool = nullptr;
    std::string settingsFile; // config/<id>.toml
    std::string tempFolder;   // temp/<id>, empty when the page is made
};

class ToolPage : public QWidget {
    Q_OBJECT

  public:
    explicit ToolPage(ToolContext context, QWidget *parent = nullptr);
    ~ToolPage() override;

    const ToolContext &context() const { return context_; }

    // The tab is closing (or the window): write the settings file.
    virtual void saveSettings() {}
    // The tab is closing: stop what is running and wait until it has stopped
    // (the worker thread joined, a program it started ended). The page is
    // deleted right after, and its temp folder emptied.
    virtual void shutdown() {}

  private:
    ToolContext context_;
};

#endif
