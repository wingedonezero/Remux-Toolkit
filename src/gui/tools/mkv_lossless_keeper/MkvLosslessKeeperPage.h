// MKV Lossless Keeper's page, laid out as the Python tool's
// (python/remux_toolkit/tools/mkv_lossless_keeper/mkv_lossless_keeper_gui.py):
// the files and their tracks with what will happen to each, the log, the
// audio and subtitle filters, the buttons, two progress bars. The work is
// src/tools/mkv_lossless_keeper, run on the page's Worker.

#ifndef RTK_GUI_MKV_LOSSLESS_KEEPER_PAGE_H
#define RTK_GUI_MKV_LOSSLESS_KEEPER_PAGE_H

#include <map>
#include <string>
#include <vector>

#include "ToolPage.h"
#include "Worker.h"
#include "base/tool_settings.h"
#include "tools/mkv_lossless_keeper/mkv_lossless_keeper.h"

class QCheckBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTextEdit;
class QTreeWidget;

class MkvLosslessKeeperPage : public ToolPage {
  public:
    MkvLosslessKeeperPage(const ToolContext &context, QWidget *parent);

    void saveSettings() override;
    void shutdown() override;

    void addFiles(const QStringList &paths);

  private:
    rtk::mkv_lossless_keeper::Filters filters() const;
    void clearAll();
    void startAnalyze();
    void startProcess();
    void processDone(const std::vector<rtk::mkv_lossless_keeper::FileResult> &results);
    void refreshTree();
    void setBusy(bool busy, const QString &text);
    void onProgress(std::size_t done, std::size_t total);

    rtk::ToolSettings settings_;
    Worker worker_;
    std::vector<std::string> files_; // in the order added, none twice
    std::map<std::string, rtk::mkv_lossless_keeper::FileAnalysis> analyses_;

    QTreeWidget *tree_ = nullptr;
    QTextEdit *log_ = nullptr;
    std::vector<std::pair<std::string, QCheckBox *>> audioBoxes_, subBoxes_;
    QLineEdit *audioLangs_ = nullptr, *subLangs_ = nullptr;
    QCheckBox *keepUnd_ = nullptr, *clearTitle_ = nullptr;
    QPushButton *add_ = nullptr, *analyze_ = nullptr, *process_ = nullptr, *clear_ = nullptr;
    QWidget *fileRow_ = nullptr;
    QLabel *fileLabel_ = nullptr, *status_ = nullptr;
    QProgressBar *fileBar_ = nullptr, *progress_ = nullptr;
};

#endif
