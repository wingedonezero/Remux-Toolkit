// TMM Cleaner's page, laid out as the Python tool's
// (python/remux_toolkit/tools/tmm_cleaner/tmm_cleaner_gui.py): the dropped
// folders on the left, the files flagged in the chosen one on the right, a
// log underneath. The work is src/tools/tmm_cleaner and runs on the window's
// thread, as in the Python tool: a scan is a walk of a few folders.

#ifndef RTK_GUI_TMM_CLEANER_PAGE_H
#define RTK_GUI_TMM_CLEANER_PAGE_H

#include <map>
#include <string>
#include <vector>

#include "ToolPage.h"
#include "base/tool_settings.h"
#include "tools/tmm_cleaner/tmm_cleaner.h"

class QCheckBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

class TmmCleanerPage : public ToolPage {
  public:
    TmmCleanerPage(const ToolContext &context, QWidget *parent);

    void saveSettings() override;

    void addFolders(const QStringList &paths);

  protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

  private:
    struct Folder {
        std::string path; // its real path
        std::vector<rtk::tmm_cleaner::Entry> entries;
        QListWidgetItem *item = nullptr;
    };

    void log(const QString &message);
    rtk::tmm_cleaner::Options options() const;
    Folder *find(const std::string &path);
    void scanOne(Folder &folder);
    void rescanAll();
    void updateLeftItem(Folder &folder);
    void populateTree();
    void setAllChecks(bool checked);
    void setSelectedChecks(bool checked);
    void updateSummary();
    void removeSelectedFolders();
    void clearAll();
    void doDelete();

    rtk::ToolSettings settings_;
    std::vector<Folder> folders_; // in the order they were added
    std::string current_;         // the chosen folder's path, or empty

    QCheckBox *optImages_ = nullptr, *optNfo_ = nullptr, *optSubs_ = nullptr, *optRecurse_ = nullptr,
              *optRmdirs_ = nullptr;
    QListWidget *folderList_ = nullptr;
    QTreeWidget *tree_ = nullptr;
    QPushButton *delete_ = nullptr;
    QLabel *summary_ = nullptr, *status_ = nullptr;
    QPlainTextEdit *logView_ = nullptr;
};

#endif
