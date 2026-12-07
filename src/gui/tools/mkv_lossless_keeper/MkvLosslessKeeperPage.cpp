#include "tools/mkv_lossless_keeper/MkvLosslessKeeperPage.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <set>
#include <utility>

#include <QCheckBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFont>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QSplitter>
#include <QTextEdit>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "base/log.h"
#include "base/pyos.h"

namespace keeper = rtk::mkv_lossless_keeper;

namespace {

QString qs(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}
std::string utf8(const QString &text) {
    return text.toUtf8().toStdString();
}

// The files and tracks tree: takes .mkv files and folders dropped on it.
class DropTree : public QTreeWidget {
  public:
    DropTree() {
        setAcceptDrops(true);
        setHeaderLabels({QStringLiteral("File / Track"), QStringLiteral("Codec"), QStringLiteral("Language"),
                         QStringLiteral("Action")});
        setColumnWidth(0, 420);
        setColumnWidth(1, 220);
        setColumnWidth(2, 90);
    }
    std::function<void(const QStringList &)> onFiles;

  protected:
    void dragEnterEvent(QDragEnterEvent *e) override {
        if (e->mimeData()->hasUrls()) e->acceptProposedAction();
    }
    void dragMoveEvent(QDragMoveEvent *e) override {
        if (e->mimeData()->hasUrls()) e->acceptProposedAction();
    }
    void dropEvent(QDropEvent *e) override {
        std::vector<std::string> dropped;
        for (const QUrl &url : e->mimeData()->urls())
            dropped.push_back(QFile::encodeName(url.toLocalFile()).toStdString());
        QStringList paths;
        for (const std::string &path : keeper::mkv_files(dropped)) paths.append(QFile::decodeName(path.c_str()));
        if (!paths.isEmpty() && onFiles) onFiles(paths);
        e->acceptProposedAction();
    }
};

QString audioTip(std::string_view key) {
    if (key == "dts_core")
        return QStringLiteral("Remove plain DTS tracks (the lossy core, DTS-ES, DTS 96/24).\n"
                              "DTS-HD Master Audio is lossless and is never matched by this.");
    if (key == "dts_hra") return QStringLiteral("Remove DTS-HD High Resolution and DTS Express tracks (both lossy).");
    if (key == "ac3") return QStringLiteral("Remove AC-3 (Dolby Digital) tracks.");
    if (key == "eac3") return QStringLiteral("Remove E-AC-3 (Dolby Digital Plus) tracks, Atmos-in-E-AC-3 included.");
    if (key == "aac") return QStringLiteral("Remove AAC tracks.");
    if (key == "mp3") return QStringLiteral("Remove MP3 and MP2 (MPEG audio) tracks.");
    if (key == "opus") return QStringLiteral("Remove Opus tracks. Off by default.");
    return QStringLiteral("Remove Vorbis tracks. Off by default.");
}
QString subTip(std::string_view key) {
    if (key == "srt") return QStringLiteral("Remove SRT (SubRip) text subtitle tracks.");
    if (key == "ass") return QStringLiteral("Remove SSA / ASS styled text subtitle tracks.");
    if (key == "pgs") return QStringLiteral("Remove PGS picture subtitle tracks (Blu-ray).");
    return QStringLiteral("Remove VobSub picture subtitle tracks (DVD).");
}

// The setting a category's checkbox is kept under.
std::string audioKey(std::string_view category) {
    return "remove_" + std::string(category);
}
std::string subKey(std::string_view category) {
    return "sub_remove_" + std::string(category);
}

std::vector<rtk::SettingDefault> defaults() {
    std::vector<rtk::SettingDefault> out;
    for (const keeper::Category &c : keeper::audio_categories()) out.push_back({audioKey(c.key), c.checked});
    out.push_back({"audio_keep_langs", std::string()});
    for (const keeper::Category &c : keeper::subtitle_categories()) out.push_back({subKey(c.key), c.checked});
    out.push_back({"sub_keep_langs", std::string()});
    out.push_back({"keep_und", true});
    out.push_back({"clear_title", true});
    return out;
}

} // namespace

MkvLosslessKeeperPage::MkvLosslessKeeperPage(const ToolContext &context, QWidget *parent)
    : ToolPage(context, parent), settings_(context.settingsFile, defaults()) {
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(
        new QLabel(QStringLiteral("Drag & drop MKV files or folders below (folders are scanned recursively).")));

    auto *splitter = new QSplitter(Qt::Vertical);
    layout->addWidget(splitter, 1);
    auto *tree = new DropTree;
    tree->onFiles = [this](const QStringList &paths) { addFiles(paths); };
    tree_ = tree;
    splitter->addWidget(tree_);
    log_ = new QTextEdit;
    log_->setReadOnly(true);
    log_->setFont(QFont(QStringLiteral("Monospace"), 9));
    splitter->addWidget(log_);
    splitter->setSizes({460, 200});

    const auto refresh = [this] { refreshTree(); };
    auto *filtersRow = new QHBoxLayout;

    // audio: the codec boxes and the languages to keep
    auto *audio = new QGroupBox(QStringLiteral("Audio — remove these track types"));
    auto *audioLayout = new QVBoxLayout(audio);
    auto *cols = new QHBoxLayout;
    auto *col1 = new QVBoxLayout, *col2 = new QVBoxLayout;
    cols->addLayout(col1);
    cols->addLayout(col2);
    audioLayout->addLayout(cols);
    std::size_t index = 0;
    for (const keeper::Category &c : keeper::audio_categories()) {
        auto *box = new QCheckBox(qs(c.label));
        box->setChecked(c.checked);
        connect(box, &QCheckBox::checkStateChanged, this, refresh);
        box->setToolTip(audioTip(c.key));
        audioBoxes_.emplace_back(std::string(c.key), box);
        (index++ < 4 ? col1 : col2)->addWidget(box);
    }
    auto *lossless = new QLabel(qs(keeper::kLosslessLabel));
    lossless->setStyleSheet(QStringLiteral("color: green;"));
    lossless->setToolTip(QStringLiteral(
        "These, WavPack, and any codec this tool does not know are never removed for their codec.\n"
        "Only \"Keep only languages\" can leave one out. A file is skipped rather than left with no audio."));
    col2->addWidget(lossless);
    auto *audioLangRow = new QHBoxLayout;
    audioLangRow->addWidget(new QLabel(QStringLiteral("Keep only languages:")));
    audioLangs_ = new QLineEdit;
    audioLangs_->setPlaceholderText(QStringLiteral("blank = keep all  •  e.g. eng, jpn"));
    audioLangs_->setToolTip(
        QStringLiteral("Comma/space-separated language codes (eng, jpn, spa… or en, ja, es).\n"
                       "Leave blank to keep all languages. Applies to ALL audio, lossless included."));
    connect(audioLangs_, &QLineEdit::textChanged, this, refresh);
    audioLangRow->addWidget(audioLangs_, 1);
    audioLayout->addLayout(audioLangRow);
    filtersRow->addWidget(audio, 3);

    // subtitles: the type boxes and the languages to keep
    auto *subs = new QGroupBox(QStringLiteral("Subtitles — remove these types"));
    auto *subsLayout = new QVBoxLayout(subs);
    auto *subCols = new QHBoxLayout;
    auto *scol1 = new QVBoxLayout, *scol2 = new QVBoxLayout;
    subCols->addLayout(scol1);
    subCols->addLayout(scol2);
    subsLayout->addLayout(subCols);
    index = 0;
    for (const keeper::Category &c : keeper::subtitle_categories()) {
        auto *box = new QCheckBox(qs(c.label));
        box->setChecked(c.checked);
        connect(box, &QCheckBox::checkStateChanged, this, refresh);
        box->setToolTip(subTip(c.key));
        subBoxes_.emplace_back(std::string(c.key), box);
        (index++ < 2 ? scol1 : scol2)->addWidget(box);
    }
    auto *subNote = new QLabel(QStringLiteral("Other subtitle types are only affected by the language filter."));
    subNote->setStyleSheet(QStringLiteral("color: gray; font-size: 11px;"));
    subsLayout->addWidget(subNote);
    auto *subLangRow = new QHBoxLayout;
    subLangRow->addWidget(new QLabel(QStringLiteral("Keep only languages:")));
    subLangs_ = new QLineEdit;
    subLangs_->setPlaceholderText(QStringLiteral("blank = keep all  •  e.g. eng"));
    subLangs_->setToolTip(QStringLiteral("Comma/space-separated language codes (eng, jpn, spa… or en, ja, es).\n"
                                         "Leave blank to keep all subtitle languages."));
    connect(subLangs_, &QLineEdit::textChanged, this, refresh);
    subLangRow->addWidget(subLangs_, 1);
    subsLayout->addLayout(subLangRow);
    keepUnd_ = new QCheckBox(QStringLiteral("Language filters keep untagged (und) tracks"));
    keepUnd_->setChecked(true);
    keepUnd_->setToolTip(
        QStringLiteral("When a language keep-list is set, tracks with no language tag (und) are\n"
                       "kept anyway. Uncheck to remove untagged tracks too. Applies to audio and subs."));
    connect(keepUnd_, &QCheckBox::checkStateChanged, this, refresh);
    subsLayout->addWidget(keepUnd_);
    filtersRow->addWidget(subs, 2);
    layout->addLayout(filtersRow);

    auto *titleRow = new QHBoxLayout;
    clearTitle_ = new QCheckBox(
        QStringLiteral("Clear container title (MakeMKV's \"Disc 1 Title X\" — players then show the filename)"));
    clearTitle_->setChecked(true);
    clearTitle_->setToolTip(
        QStringLiteral("Blanks the MKV segment title via mkvmerge --title \"\" in the same pass\n"
                       "as track removal. Files whose only change is the title still get processed."));
    connect(clearTitle_, &QCheckBox::checkStateChanged, this, refresh);
    titleRow->addWidget(clearTitle_);
    titleRow->addStretch(1);
    layout->addLayout(titleRow);

    auto *buttons = new QHBoxLayout;
    add_ = new QPushButton(QStringLiteral("Add Files…"));
    connect(add_, &QPushButton::clicked, this, [this] {
        const QStringList paths = QFileDialog::getOpenFileNames(this, QStringLiteral("Select MKV files"), QString(),
                                                                QStringLiteral("MKV files (*.mkv)"));
        if (!paths.isEmpty()) addFiles(paths);
    });
    analyze_ = new QPushButton(QStringLiteral("Analyze"));
    connect(analyze_, &QPushButton::clicked, this, [this] { startAnalyze(); });
    process_ = new QPushButton(QStringLiteral("Process (remove && verify)"));
    connect(process_, &QPushButton::clicked, this, [this] { startProcess(); });
    process_->setEnabled(false);
    clear_ = new QPushButton(QStringLiteral("Clear List"));
    connect(clear_, &QPushButton::clicked, this, [this] { clearAll(); });
    add_->setToolTip(QStringLiteral("Choose .mkv files to add. Files and folders can also be dragged onto the list."));
    analyze_->setToolTip(
        QStringLiteral("Read every file's tracks (mkvmerge -J) and show what the filters below would do to each.\n"
                       "Nothing is written."));
    process_->setToolTip(
        QStringLiteral("For every analyzed file with something to change: write a copy beside it as \"Name (1).mkv\"\n"
                       "without the removed tracks, then read the copy back and check it against the plan.\n"
                       "The source file is never changed or deleted."));
    clear_->setToolTip(QStringLiteral("Empty the list and the log. Nothing on disk is changed."));
    tree_->setToolTip(
        QStringLiteral("Each file and its tracks. Action shows what will happen: keep or REMOVE per track,\n"
                       "or why the whole file is skipped. It updates as the filters change."));
    for (QPushButton *b : {add_, analyze_, process_, clear_}) buttons->addWidget(b);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    fileLabel_ = new QLabel(QStringLiteral("Current file:"));
    fileBar_ = new QProgressBar;
    fileBar_->setRange(0, 100);
    fileRow_ = new QWidget;
    auto *fileRowLayout = new QHBoxLayout(fileRow_);
    fileRowLayout->addWidget(fileLabel_);
    fileRowLayout->addWidget(fileBar_, 1);
    fileRow_->setVisible(false);
    layout->addWidget(fileRow_);

    progress_ = new QProgressBar;
    progress_->setFormat(QStringLiteral("Overall: %v / %m files"));
    progress_->setVisible(false);
    layout->addWidget(progress_);

    status_ = new QLabel(QStringLiteral("Ready. Add files, Analyze, then Process."));
    layout->addWidget(status_);

    for (const rtk::Error &problem : settings_.load()) rtk::log_error(problem);
    for (const auto &[key, box] : audioBoxes_) box->setChecked(settings_.flag(audioKey(key)));
    for (const auto &[key, box] : subBoxes_) box->setChecked(settings_.flag(subKey(key)));
    audioLangs_->setText(qs(settings_.text("audio_keep_langs")));
    subLangs_->setText(qs(settings_.text("sub_keep_langs")));
    keepUnd_->setChecked(settings_.flag("keep_und"));
    clearTitle_->setChecked(settings_.flag("clear_title"));
}

void MkvLosslessKeeperPage::saveSettings() {
    for (const auto &[key, box] : audioBoxes_) settings_.set(audioKey(key), box->isChecked());
    for (const auto &[key, box] : subBoxes_) settings_.set(subKey(key), box->isChecked());
    settings_.set("audio_keep_langs", utf8(audioLangs_->text()));
    settings_.set("sub_keep_langs", utf8(subLangs_->text()));
    settings_.set("keep_und", keepUnd_->isChecked());
    settings_.set("clear_title", clearTitle_->isChecked());
    if (auto r = settings_.save(); !r) rtk::log_error(r.error());
}

void MkvLosslessKeeperPage::shutdown() {
    worker_.stop(); // a running mkvmerge is stopped and its unfinished output removed
}

keeper::Filters MkvLosslessKeeperPage::filters() const {
    keeper::Filters f;
    for (const auto &[key, box] : audioBoxes_)
        if (box->isChecked()) f.audio_remove_cats.insert(key);
    for (const auto &[key, box] : subBoxes_)
        if (box->isChecked()) f.sub_remove_cats.insert(key);
    f.audio_keep_langs = keeper::parse_lang_list(utf8(audioLangs_->text()));
    f.sub_keep_langs = keeper::parse_lang_list(utf8(subLangs_->text()));
    f.keep_und = keepUnd_->isChecked();
    f.clear_title = clearTitle_->isChecked();
    return f;
}

void MkvLosslessKeeperPage::addFiles(const QStringList &paths) {
    int added = 0;
    for (const QString &given : paths) {
        const std::string path = QFile::encodeName(QDir::cleanPath(QDir().absoluteFilePath(given))).toStdString();
        if (std::find(files_.begin(), files_.end(), path) != files_.end()) continue;
        files_.push_back(path);
        added++;
        auto *item =
            new QTreeWidgetItem({qs(rtk::py::basename(path)), QString(), QString(), QStringLiteral("not analyzed")});
        item->setToolTip(0, qs(path));
        tree_->addTopLevelItem(item);
    }
    status_->setText(QStringLiteral("Added %1 file(s), %2 total. Click Analyze.").arg(added).arg(files_.size()));
    process_->setEnabled(false);
}

void MkvLosslessKeeperPage::clearAll() {
    files_.clear();
    analyses_.clear();
    tree_->clear();
    log_->clear();
    process_->setEnabled(false);
    status_->setText(QStringLiteral("Cleared."));
}

void MkvLosslessKeeperPage::startAnalyze() {
    if (files_.empty()) {
        QMessageBox::information(this, QStringLiteral("Nothing to do"),
                                 QStringLiteral("Add or drop some MKV files first."));
        return;
    }
    if (worker_.running()) return;
    setBusy(true, QStringLiteral("Analyzing…"));
    analyses_.clear();
    const std::vector<std::string> files = files_;
    worker_.start(
        this,
        [this, files](const std::atomic<bool> &cancel, const Worker::Post &post) {
            for (std::size_t i = 0; i < files.size() && !cancel.load(); i++) {
                keeper::FileAnalysis fa = keeper::analyze_file(files[i], &cancel);
                post([this, fa = std::move(fa), i, total = files.size()] {
                    const QString what = fa.error.empty() ? QStringLiteral("%1 video, %2 audio, %3 subs")
                                                                .arg(fa.n_video)
                                                                .arg(fa.audio.size())
                                                                .arg(fa.subs.size())
                                                          : QStringLiteral("ERROR %1").arg(qs(fa.error));
                    log_->append(QStringLiteral("ANALYZED %1: %2").arg(qs(rtk::py::basename(fa.path)), what));
                    analyses_[fa.path] = fa;
                    onProgress(i + 1, total);
                });
            }
        },
        [this] {
            refreshTree();
            setBusy(false, QStringLiteral("Analysis complete. Review the plan, then Process."));
            process_->setEnabled(true);
        });
}

void MkvLosslessKeeperPage::refreshTree() {
    const keeper::Filters f = filters();
    tree_->clear();
    for (const std::string &path : files_) {
        const auto found = analyses_.find(path);
        if (found == analyses_.end()) {
            auto *item = new QTreeWidgetItem(
                {qs(rtk::py::basename(path)), QString(), QString(), QStringLiteral("not analyzed")});
            item->setToolTip(0, qs(path));
            tree_->addTopLevelItem(item);
            continue;
        }
        const keeper::FileAnalysis &fa = found->second;
        const keeper::Plan plan = keeper::plan_for_file(fa, f);
        QString action;
        if (plan.skip && !plan.skip->empty()) {
            action = qs(*plan.skip);
        } else {
            QStringList parts;
            const std::size_t removing = plan.remove_audio.size() + plan.remove_subs.size();
            if (removing) parts.append(QStringLiteral("will remove %1 track(s)").arg(removing));
            if (plan.clear_title) parts.append(QStringLiteral("clear title"));
            action = parts.join(QStringLiteral(" + "));
        }
        auto *top = new QTreeWidgetItem({qs(rtk::py::basename(path)), QString(), QString(), action});
        top->setToolTip(0, qs(path));
        tree_->addTopLevelItem(top);
        if (fa.error.empty() && !(plan.skip && plan.skip->starts_with("error"))) {
            std::set<std::int64_t> removed;
            for (const keeper::Track &t : plan.remove_audio) removed.insert(t.tid);
            for (const keeper::Track &t : plan.remove_subs) removed.insert(t.tid);
            const bool effective = !plan.skip;
            const auto child = [&](const QString &codec, const QString &language, bool willRemove) {
                auto *item = new QTreeWidgetItem(
                    {QString(), codec, language, willRemove ? QStringLiteral("REMOVE") : QStringLiteral("keep")});
                item->setForeground(3, willRemove ? Qt::red : Qt::darkGreen);
                top->addChild(item);
            };
            if (!fa.title.empty())
                child(QStringLiteral("Title: \"%1\"").arg(qs(fa.title)), QString(), effective && plan.clear_title);
            for (const auto *tracks : {&fa.audio, &fa.subs})
                for (const keeper::Track &t : *tracks) {
                    QString codec = (tracks == &fa.subs ? QStringLiteral("Sub: ") : QString()) + qs(t.codec);
                    if (!t.name.empty()) codec += QStringLiteral("  [%1]").arg(qs(t.name));
                    child(codec, qs(t.language), effective && removed.contains(t.tid));
                }
        }
        top->setExpanded(true);
    }
}

void MkvLosslessKeeperPage::startProcess() {
    if (analyses_.empty()) {
        QMessageBox::information(this, QStringLiteral("Analyze first"),
                                 QStringLiteral("Run Analyze before processing."));
        return;
    }
    const keeper::Filters f = filters();
    if (f.is_noop()) {
        QMessageBox::information(this, QStringLiteral("Nothing selected"),
                                 QStringLiteral("Check at least one track type or enter a language filter."));
        return;
    }
    if (worker_.running()) return;
    setBusy(true, QStringLiteral("Processing…"));
    std::vector<keeper::FileAnalysis> ordered;
    for (const std::string &path : files_)
        if (const auto found = analyses_.find(path); found != analyses_.end()) ordered.push_back(found->second);
    fileRow_->setVisible(true);
    auto results = std::make_shared<std::vector<keeper::FileResult>>();
    worker_.start(
        this,
        [this, ordered, f, results](const std::atomic<bool> &cancel, const Worker::Post &post) {
            keeper::ProcessEvents events;
            events.log = [this, post](const std::string &line) { post([this, line] { log_->append(qs(line)); }); };
            events.progress = [this, post](std::size_t done, std::size_t total) {
                post([this, done, total] { onProgress(done, total); });
            };
            events.file_progress = [this, post](int percent, const std::string &name) {
                post([this, percent, name] {
                    fileBar_->setValue(percent);
                    fileLabel_->setText(QStringLiteral("Current file: %1").arg(qs(name)));
                    status_->setText(QStringLiteral("Processing %1 — %2%").arg(qs(name)).arg(percent));
                });
            };
            *results = keeper::run_process(ordered, f, events, &cancel);
        },
        [this, results] { processDone(*results); });
}

void MkvLosslessKeeperPage::processDone(const std::vector<keeper::FileResult> &results) {
    setBusy(false, QStringLiteral("Done."));
    std::vector<const keeper::FileResult *> ok, skipped, failed;
    for (const keeper::FileResult &r : results) {
        if (r.status == "success")
            ok.push_back(&r);
        else if (r.status == "skipped")
            skipped.push_back(&r);
        else if (r.status == "error" || r.status == "verify-failed")
            failed.push_back(&r);
    }
    const QString rule(70, QLatin1Char('='));
    log_->append(QString());
    log_->append(rule);
    log_->append(QStringLiteral("SUMMARY: %1 succeeded, %2 skipped, %3 failed")
                     .arg(ok.size())
                     .arg(skipped.size())
                     .arg(failed.size()));
    const auto list = [this](const char *label, const std::vector<const keeper::FileResult *> &group) {
        for (const keeper::FileResult *r : group)
            log_->append(QStringLiteral("  %1 %2: %3")
                             .arg(QString::fromLatin1(label), qs(rtk::py::basename(r->path)), qs(r->detail)));
    };
    list("OK     ", ok);
    list("SKIPPED", skipped);
    list("FAILED ", failed);
    log_->append(rule);

    const QString message =
        QStringLiteral("Succeeded: %1\nSkipped: %2\nFailed: %3").arg(ok.size()).arg(skipped.size()).arg(failed.size());
    if (!failed.empty())
        QMessageBox::warning(this, QStringLiteral("Finished with problems"),
                             message + QStringLiteral("\n\nSee the log for details."));
    else
        QMessageBox::information(this, QStringLiteral("Finished"),
                                 message + QStringLiteral("\n\nAll outputs verified."));
    status_->setText(
        QStringLiteral("Done — %1 ok, %2 skipped, %3 failed.").arg(ok.size()).arg(skipped.size()).arg(failed.size()));
}

void MkvLosslessKeeperPage::onProgress(std::size_t done, std::size_t total) {
    progress_->setMaximum(static_cast<int>(total));
    progress_->setValue(static_cast<int>(done));
}

void MkvLosslessKeeperPage::setBusy(bool busy, const QString &text) {
    progress_->setVisible(busy);
    progress_->setValue(0);
    if (!busy) fileRow_->setVisible(false);
    fileBar_->setValue(0);
    fileLabel_->setText(QStringLiteral("Current file:"));
    for (QPushButton *b : {add_, analyze_, process_, clear_}) b->setEnabled(!busy);
    status_->setText(text);
}
