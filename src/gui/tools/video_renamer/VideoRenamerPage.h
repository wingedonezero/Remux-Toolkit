// The Video Episode Renamer's page, laid out as the Python tool's
// (python/remux_toolkit/tools/video_renamer/video_renamer_gui.py): the two
// folders, the mode with its language and lowest confidence, the buttons, the
// files with what each was matched to, the progress. The work is
// src/tools/video_renamer, run on the page's Worker.

#ifndef RTK_GUI_VIDEO_RENAMER_PAGE_H
#define RTK_GUI_VIDEO_RENAMER_PAGE_H

#include <memory>
#include <string>
#include <vector>

#include "ToolPage.h"
#include "Worker.h"
#include "base/tool_settings.h"
#include "tools/video_renamer/video_renamer.h"

class QComboBox;
class QDialog;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSlider;
class QSpinBox;
class QTreeWidget;

class VideoRenamerPage : public ToolPage {
  public:
    VideoRenamerPage(const ToolContext &context, QWidget *parent);

    void saveSettings() override;
    void shutdown() override;

  private:
    void makeSettingsDialog();
    void openSettings();
    void modeChanged();
    void setBusy(bool busy);
    void startMatching();
    void addMatches(const std::string &remux, const std::vector<rtk::video_renamer::Match> &matches, double threshold);
    void markContested(const std::string &reference, const std::vector<std::string> &remuxes);
    void addUnused(const std::string &reference);
    void renameMatched();

    rtk::ToolSettings settings_;
    std::shared_ptr<rtk::video_renamer::Cache> cache_;
    Worker worker_;

    QLineEdit *references_ = nullptr, *remuxes_ = nullptr, *language_ = nullptr;
    QComboBox *mode_ = nullptr;
    QLabel *languageLabel_ = nullptr, *confidenceLabel_ = nullptr, *status_ = nullptr;
    QSlider *confidence_ = nullptr;
    QPushButton *start_ = nullptr, *stop_ = nullptr, *settingsButton_ = nullptr, *clearCache_ = nullptr,
                *rename_ = nullptr;
    QTreeWidget *results_ = nullptr;
    QProgressBar *progress_ = nullptr;

    // the settings dialog: made with the page, shown by "Settings..."
    QDialog *dialog_ = nullptr;
    QSpinBox *startPercent_ = nullptr, *workers_ = nullptr;
    QComboBox *algorithm_ = nullptr;
};

#endif
