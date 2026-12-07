// The MKV splitter's page, laid out as the Python tool's
// (python/remux_toolkit/tools/mkv_splitter/mkv_splitter_gui.py): the path
// box, the mode and its own setting, then the tracks (their language can be
// typed over), the chapters (in the two manual modes) and the log, and the
// command line with its buttons. The work is src/tools/mkv_splitter.

#ifndef RTK_GUI_MKV_SPLITTER_PAGE_H
#define RTK_GUI_MKV_SPLITTER_PAGE_H

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ToolPage.h"
#include "Worker.h"
#include "base/tool_settings.h"
#include "tools/mkv_splitter/mkv_splitter.h"

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTableWidget;
class QTableWidgetItem;

class MkvSplitterPage : public ToolPage {
  public:
    MkvSplitterPage(const ToolContext &context, QWidget *parent);

    void saveSettings() override;
    void shutdown() override;

  private:
    std::string mode() const;
    void setControlsEnabled(bool enabled);
    void onModeChanged();
    void onPathsDropped(const QStringList &paths);
    void populateChapterTable(const rtk::mkv_splitter::MkvInfo *info);
    void applyChapterCheckMode();
    void setAllChapterChecks(bool checked);
    std::vector<int> checkedChapters() const;
    void startAnalysis();
    void startBatchAnalysis(const std::vector<std::string> &files);
    void populateTrackTable();
    void generateCommand();
    void executeCommand();

    rtk::ToolSettings settings_;
    Worker analysis_, execution_;

    // what the last analysis of one file gave; nothing before one, or after a folder's
    std::optional<rtk::mkv_splitter::MkvInfo> info_;
    std::vector<std::string> splitPoints_;
    std::vector<std::pair<std::string, std::string>> batchCommands_;
    std::vector<rtk::mkv_splitter::ChapterRow> chapterRows_;
    bool populatingChapters_ = false;

    QLineEdit *path_ = nullptr, *target_ = nullptr, *timestamps_ = nullptr, *command_ = nullptr;
    QPushButton *browseFolder_ = nullptr, *analyze_ = nullptr, *generate_ = nullptr, *execute_ = nullptr;
    QComboBox *mode_ = nullptr;
    QStackedWidget *params_ = nullptr;
    QDoubleSpinBox *minDuration_ = nullptr;
    QSpinBox *numEpisodes_ = nullptr, *chaptersFromEnd_ = nullptr;
    QTableWidget *tracks_ = nullptr, *chapters_ = nullptr;
    QWidget *chaptersWidget_ = nullptr;
    QLabel *chaptersLabel_ = nullptr;
    QPlainTextEdit *log_ = nullptr;
};

#endif
