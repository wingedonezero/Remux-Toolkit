// The Segment Replacer's page: the two files, which chapter to replace and
// which of the replacement's chapters to use, Check (everything that is
// looked at before, as a list of findings, with the frames at the two joins
// to look at) and Replace (the new file made and checked). The work is
// src/tools/segment_replacer.

#ifndef RTK_GUI_SEGMENT_REPLACER_PAGE_H
#define RTK_GUI_SEGMENT_REPLACER_PAGE_H

#include <optional>
#include <vector>

#include "ToolPage.h"
#include "Worker.h"
#include "base/tool_settings.h"
#include "tools/segment_replacer/segment_replacer.h"

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableWidget;

class SegmentReplacerPage : public ToolPage {
  public:
    SegmentReplacerPage(const ToolContext &context, QWidget *parent);

    void saveSettings() override;
    void shutdown() override;

  private:
    rtk::segment_replacer::Request request() const;
    void setBusy(bool busy);
    void startCheck();
    void startReplace();
    void showFindings(const std::vector<rtk::segment_replacer::Finding> &findings, bool clear);

    rtk::ToolSettings settings_;
    Worker worker_;
    std::optional<rtk::segment_replacer::Report> report_; // of the files and numbers as they were when Check ran

    QLineEdit *main_ = nullptr, *replacement_ = nullptr, *suffix_ = nullptr;
    QSpinBox *chapter_ = nullptr, *useFirst_ = nullptr, *useLast_ = nullptr;
    QCheckBox *decodeCheck_ = nullptr;
    QPushButton *check_ = nullptr, *replace_ = nullptr, *stop_ = nullptr;
    QTableWidget *findings_ = nullptr;
    std::vector<QLabel *> pictures_, captions_;
    QProgressBar *progress_ = nullptr;
    QLabel *status_ = nullptr;
};

#endif
