// The Segment Replacer's page: the episode, the scenes to put in (creditless
// openings and endings), Check (where each goes, everything that is looked at
// before, and a picture of every place that differs, the episode's beside the
// scene's) and Replace (the new file made and checked). The work is
// src/tools/segment_replacer.

#ifndef RTK_GUI_SEGMENT_REPLACER_PAGE_H
#define RTK_GUI_SEGMENT_REPLACER_PAGE_H

#include <optional>
#include <string>
#include <vector>

#include "ToolPage.h"
#include "Worker.h"
#include "base/tool_settings.h"
#include "tools/segment_replacer/segment_replacer.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTabWidget;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;

class SegmentReplacerPage : public ToolPage {
  public:
    SegmentReplacerPage(const ToolContext &context, QWidget *parent);

    void saveSettings() override;
    void shutdown() override;

  private:
    QWidget *makeFiles();
    QWidget *makeDiffering();
    QWidget *makeJoins();
    void addScenes(const std::vector<std::string> &paths);
    void sceneChanged(QTreeWidgetItem *item, bool goesTo);
    rtk::segment_replacer::Request request() const;
    void stale(); // what was checked is no longer what would be made
    void setBusy(bool busy);
    void startCheck();
    void startReplace();
    void addFindings(const QString &of, const std::vector<rtk::segment_replacer::Finding> &findings);
    void keepOwn(bool after);
    void showJoins();

    rtk::ToolSettings settings_;
    Worker worker_;
    std::optional<rtk::segment_replacer::Report> report_;       // of the files as they were when Check ran
    std::vector<std::vector<std::vector<std::uint8_t>>> joins_; // per scene: the six frames at its joins

    QLineEdit *main_ = nullptr, *suffix_ = nullptr;
    QTreeWidget *scenes_ = nullptr;
    QCheckBox *decodeCheck_ = nullptr;
    QWidget *files_ = nullptr;
    QPushButton *check_ = nullptr, *replace_ = nullptr, *stop_ = nullptr, *keepAfter_ = nullptr, *keepBefore_ = nullptr;
    QTabWidget *tabs_ = nullptr;
    QTableWidget *findings_ = nullptr, *differing_ = nullptr;
    QComboBox *joinsOf_ = nullptr;
    std::vector<QLabel *> pictures_;
    QProgressBar *progress_ = nullptr;
    QLabel *status_ = nullptr;
};

#endif
