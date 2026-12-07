#include "tools/video_renamer/VideoRenamerPage.h"

#include <algorithm>
#include <string_view>
#include <thread>
#include <utility>

#include <QBrush>
#include <QColor>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "base/log.h"
#include "base/pyos.h"

namespace renamer = rtk::video_renamer;

namespace {

constexpr int kPathRole = Qt::UserRole;       // a row's file, as the bytes the disk has for its name
constexpr int kRenameRole = Qt::UserRole + 1; // a file's row: whether it is to be renamed

QString qs(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}
std::string utf8(const QString &text) {
    return text.toUtf8().toStdString();
}
QString fileName(const std::string &path) {
    return QFile::decodeName(rtk::py::basename(path).c_str());
}
std::string pathOf(const QTreeWidgetItem *item) {
    return item->data(0, kPathRole).toByteArray().toStdString();
}
bool toRename(const QTreeWidgetItem *row) {
    return row->childCount() > 0 && row->data(0, kRenameRole).toBool();
}
void setPath(QTreeWidgetItem *item, const std::string &path) {
    item->setData(0, kPathRole, QByteArray(path.data(), static_cast<qsizetype>(path.size())));
}

// A box for a folder, which can be dragged onto it.
class FolderEdit : public QLineEdit {
  public:
    using QLineEdit::QLineEdit;

  protected:
    void dragEnterEvent(QDragEnterEvent *e) override {
        e->mimeData()->hasUrls() ? e->acceptProposedAction() : QLineEdit::dragEnterEvent(e);
    }
    void dragMoveEvent(QDragMoveEvent *e) override {
        e->mimeData()->hasUrls() ? e->acceptProposedAction() : QLineEdit::dragMoveEvent(e);
    }
    void dropEvent(QDropEvent *e) override {
        for (const QUrl &url : e->mimeData()->urls())
            if (url.isLocalFile()) {
                setText(url.toLocalFile());
                e->acceptProposedAction();
                return;
            }
        QLineEdit::dropEvent(e);
    }
};

QString modeTip(std::string_view id) {
    if (id == "correlation")
        return QStringLiteral("Lays 20 pieces of 15 seconds of each file's sound over the reference's and measures how "
                              "well they fit, on the GPU.\n"
                              "The surest of the modes when both files have the same sound track (the same language "
                              "and mix), whatever the codec.\n"
                              "Each reference is taken by one file only. Also shows how late one sound is against the "
                              "other.");
    if (id == "chromaprint")
        return QStringLiteral("Compares AcoustID fingerprints of the first two minutes of sound. Very quick.\n"
                              "Two episodes that open with the same song are alike to it, so look at the scores.");
    if (id == "peak_matcher")
        return QStringLiteral("Compares the loud spots of two minutes of sound and how they follow one another (as "
                              "Shazam does).\n"
                              "Scores run low even for a right match: the gap to the other episodes is what tells.");
    if (id == "invariant_matcher")
        return QStringLiteral("As Peak Matcher, with closer pitches and a longer reach between two loud spots.\n"
                              "Scores run low even for a right match: the gap to the other episodes is what tells.");
    if (id == "mfcc")
        return QStringLiteral("Compares the average tone of two minutes of sound (13 numbers a file).\n"
                              "Rough: episodes of one show all sound alike to it and score high against each other.");
    return QStringLiteral("Compares 25 pictures spread over the file by their perceptual hashes.\n"
                          "For files whose sound differs (another language). Heavy cropping or hard subtitles "
                          "lower the score.");
}

std::vector<rtk::SettingDefault> defaults() {
    return {{"ref_folder", std::string()},    {"remux_folder", std::string()},
            {"language", std::string("jpn")}, {"mode", std::string("correlation")},
            {"confidence", std::int64_t{75}}, {"analysis_start_percent", std::int64_t{15}},
            {"num_workers", std::int64_t{8}}, {"chromaprint_algorithm", std::int64_t{2}}};
}

} // namespace

VideoRenamerPage::VideoRenamerPage(const ToolContext &context, QWidget *parent)
    : ToolPage(context, parent), settings_(context.settingsFile, defaults()), cache_(renamer::make_cache()) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);

    // the folders
    auto *folders = new QGroupBox(QStringLiteral("Folder Selection"));
    auto *form = new QFormLayout(folders);
    const auto folderRow = [&](const QString &label, const QString &tip, const QString &title) {
        auto *edit = new FolderEdit;
        edit->setToolTip(tip);
        auto *browse = new QPushButton(QStringLiteral("Browse..."));
        browse->setToolTip(title);
        connect(browse, &QPushButton::clicked, this, [this, edit, title] {
            const QString chosen = QFileDialog::getExistingDirectory(this, title, edit->text());
            if (!chosen.isEmpty()) edit->setText(chosen);
        });
        auto *row = new QHBoxLayout;
        row->addWidget(edit);
        row->addWidget(browse);
        form->addRow(label, row);
        return edit;
    };
    const QString kinds = QStringLiteral("Video files in it and in its sub-folders are taken (.mkv .mp4 .avi .mov .ts "
                                         ".m2ts).");
    references_ = folderRow(QStringLiteral("Reference (Correctly Named):"),
                            QStringLiteral("The folder of episodes that already have the right names. They are only "
                                           "read.\n") +
                                kinds,
                            QStringLiteral("Choose the folder of correctly named episodes"));
    remuxes_ = folderRow(QStringLiteral("Remux (To Rename):"),
                         QStringLiteral("The folder of files to rename. Nothing is renamed until you press \"Rename "
                                        "Matched Files\".\n") +
                             kinds,
                         QStringLiteral("Choose the folder of files to rename"));
    layout->addWidget(folders);

    // how to match
    auto *matching = new QGroupBox(QStringLiteral("Matching Configuration"));
    auto *row = new QHBoxLayout(matching);
    row->addWidget(new QLabel(QStringLiteral("Mode:")));
    mode_ = new QComboBox;
    for (const renamer::Mode &mode : renamer::modes()) {
        mode_->addItem(qs(mode.title), qs(mode.id));
        mode_->setItemData(mode_->count() - 1, modeTip(mode.id), Qt::ToolTipRole);
    }
    connect(mode_, &QComboBox::currentIndexChanged, this, [this] { modeChanged(); });
    row->addWidget(mode_);
    languageLabel_ = new QLabel(QStringLiteral("Language:"));
    row->addWidget(languageLabel_);
    language_ = new QLineEdit;
    language_->setMaximumWidth(60);
    language_->setPlaceholderText(QStringLiteral("jpn"));
    language_->setToolTip(
        QStringLiteral("Which sound track of each file to listen to, by its language code as the file states it (jpn, "
                       "eng).\n"
                       "A commentary track of that language is passed over when there is another. A file without that "
                       "language,\n"
                       "or this box left empty: the file's first sound track."));
    row->addWidget(language_);
    row->addWidget(new QLabel(QStringLiteral("Min Confidence:")));
    confidence_ = new QSlider(Qt::Horizontal);
    confidence_->setRange(50, 95);
    confidence_->setTickPosition(QSlider::TicksBelow);
    confidence_->setTickInterval(5);
    confidence_->setToolTip(
        QStringLiteral("The lowest score that counts as a match. A file whose best reference scores less is left "
                       "Unmatched and is not renamed.\n"
                       "The modes score on scales of their own: what is high for one is low for another."));
    confidenceLabel_ = new QLabel;
    connect(confidence_, &QSlider::valueChanged, this,
            [this](int v) { confidenceLabel_->setText(QStringLiteral("%1%").arg(v)); });
    row->addWidget(confidence_);
    row->addWidget(confidenceLabel_);
    row->addStretch(1);
    layout->addWidget(matching);

    // the buttons
    auto *buttons = new QHBoxLayout;
    const auto button = [&](const QString &text, const QString &tip, void (VideoRenamerPage::*action)()) {
        auto *made = new QPushButton(text);
        made->setToolTip(tip);
        connect(made, &QPushButton::clicked, this, action);
        buttons->addWidget(made);
        return made;
    };
    start_ = button(QStringLiteral("Start Matching"),
                    QStringLiteral("Reads the files of both folders and finds the reference each file is most like. "
                                   "Nothing is changed on disk."),
                    &VideoRenamerPage::startMatching);
    stop_ = new QPushButton(QStringLiteral("Stop"));
    stop_->setToolTip(QStringLiteral("Stops the matching. What was found so far stays in the list."));
    connect(stop_, &QPushButton::clicked, this, [this] {
        worker_.cancel();
        stop_->setEnabled(false);
        status_->setText(QStringLiteral("Stopping..."));
    });
    buttons->addWidget(stop_);
    settingsButton_ = button(QStringLiteral("Settings..."),
                             QStringLiteral("Where in a file the analysis starts, how many files are analysed at once, "
                                            "and Chromaprint's algorithm."),
                             &VideoRenamerPage::openSettings);
    clearCache_ = new QPushButton(QStringLiteral("Clear Cache"));
    clearCache_->setToolTip(QStringLiteral(
        "Forgets what was worked out of the files and empties the list. What is worked out is kept in "
        "memory while this tab is open,\n"
        "so that a second run is quick; clear it when a file was replaced by another of the same name."));
    connect(clearCache_, &QPushButton::clicked, this, [this] {
        renamer::clear(*cache_);
        results_->clear();
        rename_->setEnabled(false);
        status_->setText(QStringLiteral("Cache cleared"));
    });
    buttons->addWidget(clearCache_);
    buttons->addStretch(1);
    rename_ = button(QStringLiteral("Rename Matched Files"),
                     QStringLiteral("Gives every file marked Matched the name of its reference, keeping its own "
                                    "extension and folder. You are asked first.\n"
                                    "Files marked Conflict are left alone, and a file is never renamed onto one that "
                                    "is already there."),
                     &VideoRenamerPage::renameMatched);
    layout->addLayout(buttons);

    // what was found
    results_ = new QTreeWidget;
    results_->setColumnCount(4);
    results_->setHeaderLabels({QStringLiteral("Original Name / Proposed Name"), QStringLiteral("Confidence"),
                               QStringLiteral("Match Info"), QStringLiteral("Status")});
    results_->setSortingEnabled(true);
    results_->sortByColumn(0, Qt::AscendingOrder);
    results_->header()->setStretchLastSection(false);
    results_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int column = 1; column < 4; column++)
        results_->header()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    results_->setToolTip(QStringLiteral(
        "One row a file to rename, with the reference it was matched to under it.\n"
        "Green, Matched: will be renamed. Red, Unmatched: no reference scored high enough.\n"
        "Orange, Conflict: another file was matched to the same reference. At most one can be right, so neither is\n"
        "renamed; hover to see which. Correlation mode, or a higher Min Confidence, usually settles it.\n"
        "Grey, Unused: a reference no file was matched to. Hover a file to see every reference's score."));
    layout->addWidget(results_, 1);

    auto *bottom = new QHBoxLayout;
    status_ = new QLabel(QStringLiteral("Ready"));
    progress_ = new QProgressBar;
    progress_->setRange(0, 100);
    progress_->setValue(0);
    bottom->addWidget(status_, 1);
    bottom->addWidget(progress_);
    layout->addLayout(bottom);

    makeSettingsDialog();

    for (const rtk::Error &problem : settings_.load()) rtk::log_error(problem);
    references_->setText(qs(settings_.text("ref_folder")));
    remuxes_->setText(qs(settings_.text("remux_folder")));
    language_->setText(qs(settings_.text("language")));
    if (const int i = mode_->findData(qs(settings_.text("mode"))); i >= 0) mode_->setCurrentIndex(i);
    confidence_->setValue(static_cast<int>(std::clamp<std::int64_t>(settings_.whole("confidence"), 50, 95)));
    confidenceLabel_->setText(QStringLiteral("%1%").arg(confidence_->value()));
    modeChanged();
    setBusy(false);
}

void VideoRenamerPage::makeSettingsDialog() {
    dialog_ = new QDialog(this);
    dialog_->setWindowTitle(QStringLiteral("Renamer Settings"));
    dialog_->setMinimumWidth(500);
    auto *layout = new QVBoxLayout(dialog_);
    auto *group = new QGroupBox(QStringLiteral("General Matching Settings"));
    auto *form = new QFormLayout(group);

    startPercent_ = new QSpinBox;
    startPercent_->setRange(0, 40);
    startPercent_->setSuffix(QStringLiteral(" %"));
    startPercent_->setToolTip(
        QStringLiteral("How far into a file the analysed stretch starts, so that an opening every episode shares is "
                       "passed over.\n"
                       "Peak Matcher, Invariant Matcher and MFCC listen to two minutes from there; Perceptual Hash "
                       "leaves out this much at both ends.\n"
                       "Correlation and Chromaprint do not use it."));
    form->addRow(QStringLiteral("Analysis Start Offset (%):"), startPercent_);

    workers_ = new QSpinBox;
    const int threads = static_cast<int>(std::thread::hardware_concurrency());
    workers_->setRange(1, threads > 0 ? threads * 2 : 24);
    workers_->setSuffix(QStringLiteral(" threads"));
    workers_->setToolTip(
        QStringLiteral("How many files are read and analysed at once. More is quicker on an SSD and slower on a hard "
                       "disk;\n"
                       "each one holds its file's sound in memory (Correlation: about 280 MB for a 24-minute "
                       "episode)."));
    form->addRow(QStringLiteral("Number of Workers:"), workers_);

    algorithm_ = new QComboBox;
    const std::pair<const char *, int> algorithms[] = {{"Algorithm 2 (Fast/Default)", 2},
                                                       {"Algorithm 3 (Accurate)", 3},
                                                       {"Algorithm 4 (Balanced)", 4},
                                                       {"Algorithm 5 (Latest)", 5}};
    const char *const about[] = {
        "Chromaprint's own default, and what AcoustID uses.",
        "A sound that lies between two notes counts for both, with comparison rules of its own.",
        "As 2, with silence at the start of the sound left out.",
        "As 2, looking at pieces of sound half as long: about a third more values for the same sound.",
    };
    for (std::size_t i = 0; i < std::size(algorithms); i++) {
        algorithm_->addItem(QString::fromLatin1(algorithms[i].first), algorithms[i].second);
        algorithm_->setItemData(static_cast<int>(i), QString::fromLatin1(about[i]), Qt::ToolTipRole);
    }
    algorithm_->setToolTip(
        QStringLiteral("Which of Chromaprint's fingerprints the Chromaprint mode uses. Both folders are always done "
                       "with the same one."));
    form->addRow(QStringLiteral("Chromaprint Algorithm:"), algorithm_);
    layout->addWidget(group);

    auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    box->button(QDialogButtonBox::Ok)->setToolTip(QStringLiteral("Keep these settings; the next run uses them."));
    box->button(QDialogButtonBox::Cancel)->setToolTip(QStringLiteral("Leave the settings as they were."));
    connect(box, &QDialogButtonBox::accepted, dialog_, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, dialog_, &QDialog::reject);
    connect(dialog_, &QDialog::accepted, this, [this] {
        settings_.set("analysis_start_percent", std::int64_t{startPercent_->value()});
        settings_.set("num_workers", std::int64_t{workers_->value()});
        settings_.set("chromaprint_algorithm", std::int64_t{algorithm_->currentData().toInt()});
        saveSettings();
        status_->setText(QStringLiteral("Settings saved."));
    });
    layout->addWidget(box);
}

void VideoRenamerPage::openSettings() {
    startPercent_->setValue(static_cast<int>(settings_.whole("analysis_start_percent")));
    workers_->setValue(static_cast<int>(settings_.whole("num_workers")));
    const int algorithm = algorithm_->findData(static_cast<int>(settings_.whole("chromaprint_algorithm")));
    algorithm_->setCurrentIndex(std::max(algorithm, 0));
    dialog_->open();
}

// The language is the sound modes' business only.
void VideoRenamerPage::modeChanged() {
    const renamer::Mode *mode = renamer::find_mode(utf8(mode_->currentData().toString()));
    mode_->setToolTip(QStringLiteral("How two files are told to be the same episode. This one:\n") +
                      modeTip(mode ? mode->id : std::string_view()));
    languageLabel_->setVisible(mode && mode->audio);
    language_->setVisible(mode && mode->audio);
}

void VideoRenamerPage::saveSettings() {
    settings_.set("ref_folder", utf8(references_->text()));
    settings_.set("remux_folder", utf8(remuxes_->text()));
    settings_.set("language", utf8(language_->text()));
    settings_.set("mode", utf8(mode_->currentData().toString()));
    settings_.set("confidence", std::int64_t{confidence_->value()});
    if (auto r = settings_.save(); !r) rtk::log_error(r.error());
}

void VideoRenamerPage::shutdown() {
    worker_.stop();
}

void VideoRenamerPage::setBusy(bool busy) {
    for (QWidget *w : std::initializer_list<QWidget *>{start_, settingsButton_, clearCache_, references_, remuxes_,
                                                       mode_, language_, confidence_})
        w->setEnabled(!busy);
    stop_->setEnabled(busy);
    // only a finished run can be renamed: the files are not being read any more
    bool matched = false;
    for (int i = 0; i < results_->topLevelItemCount(); i++) matched |= toRename(results_->topLevelItem(i));
    rename_->setEnabled(!busy && matched);
}

void VideoRenamerPage::startMatching() {
    if (worker_.running()) return;
    const std::string refFolder = QFile::encodeName(references_->text().trimmed()).toStdString(),
                      remuxFolder = QFile::encodeName(remuxes_->text().trimmed()).toStdString();
    if (refFolder.empty() || remuxFolder.empty()) {
        QMessageBox::warning(this, QStringLiteral("Error"), QStringLiteral("Please select both folders"));
        return;
    }
    const std::vector<std::string> refs = renamer::video_files(refFolder), files = renamer::video_files(remuxFolder);
    if (refs.empty() || files.empty()) {
        QMessageBox::warning(this, QStringLiteral("Error"),
                             QStringLiteral("No video files found in one or both folders."));
        return;
    }
    renamer::Settings run;
    run.mode = utf8(mode_->currentData().toString());
    run.language = utf8(language_->text().trimmed());
    run.threshold = confidence_->value() / 100.0;
    run.num_workers = static_cast<int>(settings_.whole("num_workers"));
    run.analysis_start_percent = static_cast<int>(settings_.whole("analysis_start_percent"));
    run.chromaprint_algorithm = static_cast<int>(settings_.whole("chromaprint_algorithm"));

    results_->clear();
    status_->setText(QStringLiteral("Starting %1...").arg(mode_->currentText()));
    progress_->setValue(0);
    setBusy(true);
    worker_.start(
        this,
        [this, refs, files, run, cache = cache_](const std::atomic<bool> &cancel, const Worker::Post &post) {
            renamer::Events events;
            events.progress = [&](const std::string &message, int percent) {
                post([this, message, percent] {
                    status_->setText(qs(message));
                    progress_->setValue(percent);
                });
            };
            events.match_list = [&](const std::string &remux, const std::vector<renamer::Match> &matches) {
                post([this, remux, matches, threshold = run.threshold] { addMatches(remux, matches, threshold); });
            };
            events.contested_ref = [&](const std::string &ref, const std::vector<std::string> &by) {
                post([this, ref, by] { markContested(ref, by); });
            };
            events.unused_ref = [&](const std::string &ref) { post([this, ref] { addUnused(ref); }); };
            if (const auto done = renamer::run_matching(refs, files, run, *cache, events, &cancel); !done) {
                rtk::log_error(done.error());
                post([this, text = done.error().text] {
                    QMessageBox::critical(this, QStringLiteral("Matching failed"), qs(text));
                });
            }
        },
        [this] { setBusy(false); });
}

void VideoRenamerPage::addMatches(const std::string &remux, const std::vector<renamer::Match> &matches,
                                  double threshold) {
    auto *row = new QTreeWidgetItem(results_);
    row->setText(0, fileName(remux));
    setPath(row, remux);
    row->setForeground(0, QBrush(Qt::black));
    const bool matched = !matches.empty() && matches.front().score >= threshold;
    row->setData(0, kRenameRole, matched);
    row->setText(3, matched ? QStringLiteral("Matched") : QStringLiteral("Unmatched"));
    row->setBackground(0, QBrush(matched ? QColor(144, 238, 144) : QColor(255, 182, 193)));

    // every reference it was held against, on hover
    QString all = QStringLiteral("%1\n").arg(fileName(remux));
    constexpr std::size_t kShown = 15;
    for (std::size_t i = 0; i < matches.size() && i < kShown; i++)
        all += QStringLiteral("\n%1%  %2").arg(matches[i].score * 100, 0, 'f', 1).arg(fileName(matches[i].ref));
    if (matches.size() > kShown) all += QStringLiteral("\n... and %1 more").arg(matches.size() - kShown);
    if (matches.empty())
        all += QStringLiteral("\nNo reference reached the lowest confidence, or the file could not be read.");
    row->setToolTip(0, all);

    if (matched) {
        const renamer::Match &best = matches.front();
        auto *child = new QTreeWidgetItem(row);
        child->setText(0, QStringLiteral("  └─ ") + fileName(best.ref));
        child->setText(1, QStringLiteral("%1%").arg(best.score * 100, 0, 'f', 1));
        child->setText(2, qs(best.info));
        child->setToolTip(0, QStringLiteral("Will be renamed to: ") + fileName(renamer::renamed_path(remux, best.ref)));
        setPath(child, best.ref);
    }
    row->setExpanded(true);
}

// Several files matched to one reference: one of them at most is that episode.
void VideoRenamerPage::markContested(const std::string &reference, const std::vector<std::string> &remuxes) {
    // the rows first: a row moves when what the list is sorted by changes
    std::vector<QTreeWidgetItem *> rows;
    for (int i = 0; i < results_->topLevelItemCount(); i++)
        if (std::find(remuxes.begin(), remuxes.end(), pathOf(results_->topLevelItem(i))) != remuxes.end())
            rows.push_back(results_->topLevelItem(i));
    for (QTreeWidgetItem *row : rows) {
        const std::string mine = pathOf(row);
        QString others;
        for (const std::string &other : remuxes)
            if (other != mine) others += QStringLiteral("\n    ") + fileName(other);
        row->setData(0, kRenameRole, false);
        row->setText(3, QStringLiteral("Conflict"));
        row->setBackground(0, QBrush(QColor(255, 200, 120)));
        const QString why =
            QStringLiteral("Not renamed: %1 was also matched to\n%2").arg(fileName(reference), others.mid(1));
        row->setToolTip(3, why);
        row->setToolTip(0, why + QStringLiteral("\n\n") + row->toolTip(0));
        row->child(0)->setToolTip(0, why);
    }
}

void VideoRenamerPage::addUnused(const std::string &reference) {
    auto *row = new QTreeWidgetItem(results_);
    row->setText(0, fileName(reference));
    row->setText(3, QStringLiteral("Unused"));
    row->setForeground(0, QBrush(Qt::black));
    row->setBackground(0, QBrush(QColor(220, 220, 220)));
    row->setToolTip(0, QStringLiteral("A reference no file was matched to."));
}

void VideoRenamerPage::renameMatched() {
    if (worker_.running()) return;
    std::vector<std::pair<std::string, std::string>> renames;
    for (int i = 0; i < results_->topLevelItemCount(); i++) {
        const QTreeWidgetItem *row = results_->topLevelItem(i);
        if (!toRename(row)) continue;
        const std::string from = pathOf(row);
        renames.emplace_back(from, renamer::renamed_path(from, pathOf(row->child(0))));
    }
    if (renames.empty()) {
        QMessageBox::information(this, QStringLiteral("Info"),
                                 QStringLiteral("No files with a 'Matched' status to rename."));
        return;
    }
    QString question = QStringLiteral("Rename %1 files?\n\nExamples:\n").arg(renames.size());
    for (std::size_t i = 0; i < renames.size() && i < 3; i++)
        question += QStringLiteral("%1 → %2\n").arg(fileName(renames[i].first), fileName(renames[i].second));
    if (renames.size() > 3) question += QStringLiteral("... and %1 more").arg(renames.size() - 3);
    if (QMessageBox::question(this, QStringLiteral("Confirm Rename"), question) != QMessageBox::Yes) return;

    const renamer::RenameOutcome outcome = renamer::rename_files(renames);
    renamer::clear(*cache_); // what was kept is kept by file name
    results_->clear();
    rename_->setEnabled(false);
    status_->setText(QStringLiteral("Successfully renamed %1 files.").arg(outcome.renamed));
    if (!outcome.errors.empty()) {
        QString lines;
        for (const std::string &error : outcome.errors) lines += QStringLiteral("\n") + qs(error);
        QMessageBox::warning(this, QStringLiteral("Rename Errors"),
                             QStringLiteral("Could not rename %1 file(s):").arg(outcome.errors.size()) + lines);
    }
}
