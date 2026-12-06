// The media comparator's page, laid out as the Python tool's
// (python/remux_toolkit/tools/media_comparator/media_comparator_gui.py): the
// two file paths, the action and its options, Run, and the report. The work
// is src/tools/media_comparator.
//
// The Python list of actions has a third, "Analyze Container Delay", which
// is not ported (docs/TOOLS.md) and so is not in the list here.

#ifndef RTK_GUI_MEDIA_COMPARATOR_PAGE_H
#define RTK_GUI_MEDIA_COMPARATOR_PAGE_H

#include "ToolPage.h"
#include "Worker.h"
#include "base/tool_settings.h"

class QComboBox;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTextEdit;

class MediaComparatorPage : public ToolPage {
  public:
    MediaComparatorPage(const ToolContext &context, QWidget *parent);

    void saveSettings() override;
    void shutdown() override;

  private:
    void startAction();
    void setControlsEnabled(bool enabled);

    rtk::ToolSettings settings_;
    Worker worker_;

    QLineEdit *file1_ = nullptr, *file2_ = nullptr, *normSr_ = nullptr, *normCh_ = nullptr;
    QComboBox *action_ = nullptr, *streamType_ = nullptr, *method_ = nullptr, *alignAuto_ = nullptr,
              *alignApplyTo_ = nullptr;
    QStackedWidget *options_ = nullptr;
    QSpinBox *idx1_ = nullptr, *idx2_ = nullptr, *offsetMs_ = nullptr, *winMs_ = nullptr, *noiseDb_ = nullptr,
             *minGap_ = nullptr;
    QPushButton *run_ = nullptr;
    QProgressBar *progress_ = nullptr;
    QTextEdit *report_ = nullptr;
};

#endif
