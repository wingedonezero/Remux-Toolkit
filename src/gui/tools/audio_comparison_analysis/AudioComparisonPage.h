// Audio Comparison Analysis's page, laid out after the Python tool's
// (python/remux_toolkit/tools/audio_comparison_analysis/): the files with the
// audio track taken of each, the buttons, the results side by side, the
// spectrograms, the pictures against the reference, the log, and the settings
// in a tab of their own. The work is src/tools/audio_comparison_analysis.

#ifndef RTK_GUI_AUDIO_COMPARISON_PAGE_H
#define RTK_GUI_AUDIO_COMPARISON_PAGE_H

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "ToolPage.h"
#include "Worker.h"
#include "base/tool_settings.h"
#include "tools/audio_comparison_analysis/audio_comparison_analysis.h"

class PlotView;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QTabWidget;
class QTableWidget;
class QTextEdit;
class QTreeWidget;
class QTreeWidgetItem;

class AudioComparisonPage : public ToolPage {
  public:
    AudioComparisonPage(const ToolContext &context, QWidget *parent);

    void saveSettings() override;
    void shutdown() override;

  private:
    QWidget *makeSources();
    QWidget *makeResults();
    QWidget *makeSpectrograms();
    QWidget *makeForensic();
    QWidget *makeLog();
    QWidget *makeSettings();

    void addPaths(const std::vector<std::string> &paths);
    bool addFile(const std::string &path);
    void useLanguage(const QString &language);
    void setReference(QTreeWidgetItem *item);
    void refreshSources();
    rtk::audio_comparison_analysis::Source sourceOf(QTreeWidgetItem *item) const;
    rtk::audio_comparison_analysis::Settings gatherSettings() const;
    void setBusy(bool busy);
    void run();
    void showResults();
    void showSpectrograms();
    void showForensic();
    void clearAll();
    void exportResults();

    rtk::ToolSettings settings_;
    Worker worker_;
    std::vector<rtk::audio_comparison_analysis::Result> results_;
    rtk::audio_comparison_analysis::Settings used_; // the settings those were found with
    QTreeWidgetItem *reference_ = nullptr;

    QTreeWidget *sources_ = nullptr;
    QComboBox *language_ = nullptr;
    QPushButton *run_ = nullptr, *stop_ = nullptr, *export_ = nullptr;
    QWidget *sourcesBox_ = nullptr, *settingsPanel_ = nullptr;
    QLabel *status_ = nullptr;
    QProgressBar *progress_ = nullptr;
    QLabel *same_ = nullptr;
    QTableWidget *table_ = nullptr;
    QTextEdit *verdict_ = nullptr, *log_ = nullptr;
    QCheckBox *compare_ = nullptr;
    QLabel *rightLabel_ = nullptr;
    QComboBox *left_ = nullptr, *right_ = nullptr, *forensicFile_ = nullptr, *zoom_ = nullptr;
    PlotView *leftView_ = nullptr, *rightView_ = nullptr;
    QLabel *forensicNote_ = nullptr;
    PlotView *difference_ = nullptr, *delta_ = nullptr, *clipping_ = nullptr, *limiting_ = nullptr, *wave_ = nullptr;
    std::map<std::string, QDoubleSpinBox *> boxes_; // a setting's box, by its key
};

#endif
