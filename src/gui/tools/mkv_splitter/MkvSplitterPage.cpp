#include "tools/mkv_splitter/MkvSplitterPage.h"

#include <functional>
#include <memory>

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleSpinBox>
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
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "base/log.h"
#include "base/pyos.h"
#include "base/pytext.h"

namespace splitter = rtk::mkv_splitter;

namespace {

QString qs(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}
std::string utf8(const QString &text) {
    return text.toUtf8().toStdString();
}

constexpr double kDefaultTarget = 23.0;

// The path box: takes an MKV file or a folder dragged onto it.
class DropLineEdit : public QLineEdit {
  public:
    using QLineEdit::QLineEdit;
    std::function<void(const QStringList &)> onPaths;

  protected:
    void dragEnterEvent(QDragEnterEvent *event) override {
        if (!localPaths(event->mimeData()).isEmpty())
            event->acceptProposedAction();
        else
            QLineEdit::dragEnterEvent(event);
    }
    void dragMoveEvent(QDragMoveEvent *event) override {
        if (!localPaths(event->mimeData()).isEmpty())
            event->acceptProposedAction();
        else
            QLineEdit::dragMoveEvent(event);
    }
    void dropEvent(QDropEvent *event) override {
        const QStringList paths = localPaths(event->mimeData());
        if (paths.isEmpty()) { // text dragged in: the box's own way
            QLineEdit::dropEvent(event);
            return;
        }
        setText(paths.first());
        event->acceptProposedAction();
        if (onPaths) onPaths(paths);
    }

  private:
    static QStringList localPaths(const QMimeData *mime) {
        QStringList paths;
        if (!mime->hasUrls()) return paths;
        for (const QUrl &url : mime->urls())
            if (url.isLocalFile() && !url.toLocalFile().isEmpty()) paths.append(url.toLocalFile());
        return paths;
    }
};

QWidget *formPage(const QString &label, QWidget *field) {
    auto *page = new QWidget;
    auto *layout = new QFormLayout(page);
    layout->addRow(label, field);
    return page;
}

QTableWidgetItem *fixedItem(const QString &text) {
    auto *item = new QTableWidgetItem(text);
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    return item;
}

} // namespace

MkvSplitterPage::MkvSplitterPage(const ToolContext &context, QWidget *parent)
    : ToolPage(context, parent), settings_(context.settingsFile, {{"file_path", std::string()},
                                                                  {"analysis_mode", std::string(splitter::kTimeBased)},
                                                                  {"target_duration", kDefaultTarget},
                                                                  {"min_duration", 15.0},
                                                                  {"num_episodes", std::int64_t{2}},
                                                                  {"chapters_from_end", std::int64_t{1}},
                                                                  {"timestamps", std::string()}}) {
    auto *layout = new QVBoxLayout(this);
    auto *mainSplitter = new QSplitter(Qt::Vertical);

    // ---- top: the input and the analysis ----
    auto *top = new QWidget;
    auto *topLayout = new QVBoxLayout(top);

    auto *inputGroup = new QGroupBox(QStringLiteral("Input"));
    auto *inputLayout = new QHBoxLayout(inputGroup);
    auto *path = new DropLineEdit;
    path->setAcceptDrops(true);
    path->onPaths = [this](const QStringList &paths) { onPathsDropped(paths); };
    path_ = path;
    auto *browse = new QPushButton(QStringLiteral("Browse File..."));
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString chosen = QFileDialog::getOpenFileName(this, QStringLiteral("Select MKV File"), QString(),
                                                            QStringLiteral("MKV Files (*.mkv)"));
        if (!chosen.isEmpty()) path_->setText(chosen);
    });
    browseFolder_ = new QPushButton(QStringLiteral("Browse Folder..."));
    connect(browseFolder_, &QPushButton::clicked, this, [this] {
        const QString chosen = QFileDialog::getExistingDirectory(this, QStringLiteral("Select Folder of MKV Files"));
        if (!chosen.isEmpty()) path_->setText(chosen);
    });
    browseFolder_->setVisible(false);
    inputLayout->addWidget(path_);
    inputLayout->addWidget(browse);
    inputLayout->addWidget(browseFolder_);
    topLayout->addWidget(inputGroup);

    auto *analysisGroup = new QGroupBox(QStringLiteral("Analysis Configuration"));
    auto *analysisLayout = new QFormLayout(analysisGroup);
    mode_ = new QComboBox;
    for (const std::string_view name : splitter::modes()) mode_->addItem(qs(name));
    {
        const QStringList tips = {
            QStringLiteral("Splits at the chapter start nearest each multiple of the target episode length.\n"
                           "If the disc divides into equal episodes, those exact boundaries are used.\n"
                           "A short tail (extra credits, previews) stays with the last episode."),
            QStringLiteral("Labels each chapter Long / Medium / Short by length and looks for a repeating\n"
                           "pattern of labels (e.g. S L L S). Splits where the pattern repeats."),
            QStringLiteral("Finds the runs of short chapters between main-content chapters and splits\n"
                           "at the gaps that are much longer than the average gap."),
            QStringLiteral("Groups consecutive main-content chapters, and in each gap between groups\n"
                           "splits after the shortest chapter."),
            QStringLiteral("You say how many episodes there are; it splits at the largest gaps\n"
                           "between main-content chapters."),
            QStringLiteral("Cuts the last N chapters off the file (e.g. a trailing preview or credits).\n"
                           "The only mode that takes a folder: every .mkv in it is done the same way."),
            QStringLiteral("You tick the chapters to split before, in the Chapters table.\n"
                           "Same as MKVToolNix's \"Before chapters\"."),
            QStringLiteral("You type the timestamps to split after. Chapters are not needed.\n"
                           "Same as MKVToolNix's \"After specific timestamps\"."),
        };
        for (int i = 0; i < mode_->count() && i < tips.size(); i++) mode_->setItemData(i, tips[i], Qt::ToolTipRole);
        mode_->setToolTip(
            QStringLiteral("How the split points are chosen. Hover an entry in the list for what it does.\n"
                           "All modes cut only at chapter starts (or your timestamps), at the next key frame."));
    }
    connect(mode_, &QComboBox::currentTextChanged, this, [this] { onModeChanged(); });
    analysisLayout->addRow(QStringLiteral("Analysis Mode:"), mode_);

    params_ = new QStackedWidget;
    target_ = new QLineEdit;
    target_->setPlaceholderText(QStringLiteral("mm:ss, e.g. 23:40"));
    target_->setValidator(new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral(R"(\d{1,3}(:[0-5]?\d?|\.\d{0,3})?)")), target_));
    target_->setToolTip(QStringLiteral("How long one episode runs, as mm:ss (23:40) or minutes (23.5).\n"
                                       "Each split is placed at the chapter start closest to a multiple of this."));
    minDuration_ = new QDoubleSpinBox;
    minDuration_->setToolTip(
        QStringLiteral("A chapter longer than this counts as main content (an episode's body).\n"
                       "Lower it if episodes are chaptered in parts and no single chapter is this long."));
    minDuration_->setSuffix(QStringLiteral(" min"));
    minDuration_->setRange(0.1, 240);
    numEpisodes_ = new QSpinBox;
    numEpisodes_->setRange(2, 100);
    numEpisodes_->setToolTip(
        QStringLiteral("How many episodes the file holds. The file is cut at the (this minus one) largest gaps."));
    chaptersFromEnd_ = new QSpinBox;
    chaptersFromEnd_->setRange(1, 100);
    chaptersFromEnd_->setToolTip(
        QStringLiteral("How many chapters to cut off the end. The file is split before the first of them:\n"
                       "part 001 is what you keep, part 002 is what was cut off."));

    // the chapters mode: the picking is done in the chapter table
    auto *chaptersPage = new QWidget;
    auto *chaptersPageLayout = new QVBoxLayout(chaptersPage);
    auto *chaptersHint =
        new QLabel(QStringLiteral("Analyze the file, then tick chapters in the Chapters table to split before them."));
    chaptersHint->setWordWrap(true);
    auto *chapterButtons = new QHBoxLayout;
    auto *all = new QPushButton(QStringLiteral("Select All Chapters"));
    connect(all, &QPushButton::clicked, this, [this] { setAllChapterChecks(true); });
    auto *none = new QPushButton(QStringLiteral("Clear Selection"));
    connect(none, &QPushButton::clicked, this, [this] { setAllChapterChecks(false); });
    all->setToolTip(QStringLiteral("Tick every chapter that can be a split point (all but one starting at 0:00)."));
    none->setToolTip(QStringLiteral("Untick every chapter."));
    chapterButtons->addWidget(all);
    chapterButtons->addWidget(none);
    chapterButtons->addStretch();
    chaptersPageLayout->addWidget(chaptersHint);
    chaptersPageLayout->addLayout(chapterButtons);

    timestamps_ = new QLineEdit;
    timestamps_->setPlaceholderText(QStringLiteral("e.g. 21:30, 44:10.500  (HH:MM:SS, MM:SS, or 90s)"));
    timestamps_->setToolTip(
        QStringLiteral("mkvmerge starts a new file once the stream reaches each timestamp, at the\n"
                       "next key frame. Same as mkvtoolnix's 'After specific timestamps'.\n"
                       "Double-click a row in the Chapters table to paste that chapter's start time."));
    connect(timestamps_, &QLineEdit::textChanged, this, [this] {
        if (mode() == splitter::kManualTimestamps) generateCommand();
    });

    params_->addWidget(formPage(QStringLiteral("Target Episode Duration (mm:ss):"), target_));
    params_->addWidget(formPage(QStringLiteral("Min Content Duration:"), minDuration_));
    params_->addWidget(formPage(QStringLiteral("Expected # of Episodes:"), numEpisodes_));
    params_->addWidget(formPage(QStringLiteral("Chapters to Remove from End:"), chaptersFromEnd_));
    params_->addWidget(chaptersPage);
    params_->addWidget(formPage(QStringLiteral("Split after timestamps:"), timestamps_));
    analysisLayout->addRow(params_);

    analyze_ = new QPushButton(QStringLiteral("Analyze File"));
    analyze_->setToolTip(
        QStringLiteral("Read the file's tracks and chapters and work out the split points for the chosen mode.\n"
                       "Nothing is written. The log shows how each split was decided."));
    path_->setToolTip(QStringLiteral("The MKV to split. Type or paste a path, drag a file here, or use Browse.\n"
                                     "In \"Remove Chapters from End\" mode a folder can be given instead."));
    browse->setToolTip(QStringLiteral("Choose the MKV file to split."));
    browseFolder_->setToolTip(
        QStringLiteral("Choose a folder: every .mkv directly inside it is processed (sub-folders are not)."));
    connect(analyze_, &QPushButton::clicked, this, [this] { startAnalysis(); });
    analysisLayout->addRow(analyze_);
    topLayout->addWidget(analysisGroup);
    mainSplitter->addWidget(top);

    // ---- bottom: the results ----
    auto *bottom = new QWidget;
    auto *bottomLayout = new QVBoxLayout(bottom);
    auto *resultsGroup = new QGroupBox(QStringLiteral("Results"));
    auto *resultsLayout = new QVBoxLayout(resultsGroup);
    auto *resultsSplitter = new QSplitter(Qt::Horizontal);

    auto *tracksWidget = new QWidget;
    auto *tracksLayout = new QVBoxLayout(tracksWidget);
    tracksLayout->setContentsMargins(0, 0, 0, 0);
    tracksLayout->addWidget(new QLabel(QStringLiteral("Detected Tracks:")));
    tracks_ = new QTableWidget;
    tracks_->setColumnCount(4);
    tracks_->setHorizontalHeaderLabels(
        {QStringLiteral("ID"), QStringLiteral("Type"), QStringLiteral("Codec"), QStringLiteral("Language")});
    tracks_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    tracks_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    tracks_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    tracks_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    tracks_->setSelectionBehavior(QAbstractItemView::SelectRows);
    tracks_->setToolTip(
        QStringLiteral("The file's tracks. The Language cell can be typed over (e.g. und to jpn):\n"
                       "a changed language is written to every part via mkvmerge's --language option."));
    tracksLayout->addWidget(tracks_);
    resultsSplitter->addWidget(tracksWidget);

    chaptersWidget_ = new QWidget;
    auto *chaptersLayout = new QVBoxLayout(chaptersWidget_);
    chaptersLayout->setContentsMargins(0, 0, 0, 0);
    chaptersLabel_ = new QLabel(QStringLiteral("Chapters:"));
    chaptersLayout->addWidget(chaptersLabel_);
    chapters_ = new QTableWidget;
    chapters_->setColumnCount(4);
    chapters_->setHorizontalHeaderLabels(
        {QStringLiteral("Chapter"), QStringLiteral("Start"), QStringLiteral("Duration"), QStringLiteral("Title")});
    chapters_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    chapters_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    chapters_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    chapters_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    chapters_->setSelectionBehavior(QAbstractItemView::SelectRows);
    chapters_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    connect(chapters_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (populatingChapters_ || item->column() != 0) return;
        generateCommand();
    });
    connect(chapters_, &QTableWidget::itemDoubleClicked, this, [this](QTableWidgetItem *item) {
        // in the timestamps mode: that chapter's start is added to the list
        if (mode() != splitter::kManualTimestamps) return;
        const QTableWidgetItem *first = chapters_->item(item->row(), 0);
        const QString stamp = first ? first->data(Qt::UserRole).toString() : QString();
        if (stamp.isEmpty()) return;
        const QString existing = timestamps_->text().trimmed();
        timestamps_->setText(existing.isEmpty() ? stamp : QStringLiteral("%1, %2").arg(existing, stamp));
    });
    chapters_->setToolTip(
        QStringLiteral("The file's chapters. In \"Before Chapters\" mode, tick the ones to split before.\n"
                       "In \"After Timestamps\" mode, double-click a row to add its start time to the list."));
    chaptersLayout->addWidget(chapters_);
    chaptersWidget_->setVisible(false);
    resultsSplitter->addWidget(chaptersWidget_);

    auto *logWidget = new QWidget;
    auto *logLayout = new QVBoxLayout(logWidget);
    logLayout->setContentsMargins(0, 0, 0, 0);
    logLayout->addWidget(new QLabel(QStringLiteral("Log / Output:")));
    log_ = new QPlainTextEdit;
    log_->setReadOnly(true);
    logLayout->addWidget(log_);
    resultsSplitter->addWidget(logWidget);
    resultsSplitter->setSizes({250, 320, 400});
    resultsLayout->addWidget(resultsSplitter);

    auto *commandRow = new QHBoxLayout;
    command_ = new QLineEdit;
    command_->setReadOnly(true);
    generate_ = new QPushButton(QStringLiteral("Generate Command"));
    connect(generate_, &QPushButton::clicked, this, [this] { generateCommand(); });
    execute_ = new QPushButton(QStringLiteral("Execute Command"));
    connect(execute_, &QPushButton::clicked, this, [this] { executeCommand(); });
    auto *copy = new QPushButton(QStringLiteral("Copy"));
    connect(copy, &QPushButton::clicked, this, [this] {
        if (!command_->text().isEmpty()) QApplication::clipboard()->setText(command_->text());
    });
    command_->setToolTip(
        QStringLiteral("The mkvmerge command that will run. Output is \"<name>-split-001.mkv\", -002 and so on,\n"
                       "beside the source file. The source is not changed."));
    generate_->setToolTip(
        QStringLiteral("Rebuild the command from the current split points and any language you typed over."));
    execute_->setToolTip(
        QStringLiteral("Run the command (or, after analyzing a folder, every file's command in turn).\n"
                       "mkvmerge's output appears in the log."));
    copy->setToolTip(QStringLiteral("Copy the command to the clipboard, to run it yourself."));
    log_->setToolTip(
        QStringLiteral("What the analysis decided and why, then mkvmerge's own output when the command runs."));
    commandRow->addWidget(command_, 1);
    commandRow->addWidget(generate_);
    commandRow->addWidget(execute_);
    commandRow->addWidget(copy);
    auto *commandForm = new QFormLayout;
    commandForm->addRow(QStringLiteral("Generated Command:"), commandRow);
    resultsLayout->addLayout(commandForm);

    bottomLayout->addWidget(resultsGroup);
    mainSplitter->addWidget(bottom);
    layout->addWidget(mainSplitter);

    for (const rtk::Error &problem : settings_.load()) rtk::log_error(problem);
    path_->setText(qs(settings_.text("file_path")));
    mode_->setCurrentText(qs(settings_.text("analysis_mode")));
    target_->setText(qs(splitter::format_target_duration(settings_.number("target_duration"))));
    minDuration_->setValue(settings_.number("min_duration"));
    numEpisodes_->setValue(static_cast<int>(settings_.whole("num_episodes")));
    chaptersFromEnd_->setValue(static_cast<int>(settings_.whole("chapters_from_end")));
    timestamps_->setText(qs(settings_.text("timestamps")));
    onModeChanged();
}

void MkvSplitterPage::saveSettings() {
    const auto target = splitter::parse_target_duration(utf8(target_->text()));
    settings_.set("file_path", utf8(path_->text()));
    settings_.set("analysis_mode", mode());
    settings_.set("target_duration", target ? *target : kDefaultTarget);
    settings_.set("min_duration", minDuration_->value());
    settings_.set("num_episodes", std::int64_t{numEpisodes_->value()});
    settings_.set("chapters_from_end", std::int64_t{chaptersFromEnd_->value()});
    settings_.set("timestamps", utf8(timestamps_->text()));
    if (auto r = settings_.save(); !r) rtk::log_error(r.error());
}

void MkvSplitterPage::shutdown() {
    analysis_.stop();
    execution_.stop(); // a running mkvmerge is killed
}

std::string MkvSplitterPage::mode() const {
    return utf8(mode_->currentText());
}

void MkvSplitterPage::setControlsEnabled(bool enabled) {
    analyze_->setEnabled(enabled);
    generate_->setEnabled(enabled);
    execute_->setEnabled(enabled);
}

void MkvSplitterPage::onModeChanged() {
    const std::string now = mode();
    int page = 1;
    if (now == splitter::kTimeBased) page = 0;
    if (now == splitter::kEpisodeCount) page = 2;
    if (now == splitter::kRemoveFromEnd) page = 3;
    if (now == splitter::kManualChapters) page = 4;
    if (now == splitter::kManualTimestamps) page = 5;
    params_->setCurrentIndex(page);

    // a folder can only be given in the remove mode
    const bool removing = now == splitter::kRemoveFromEnd;
    browseFolder_->setVisible(removing);
    path_->setPlaceholderText(removing ? QStringLiteral("Drag an MKV or folder here, or select/paste a path...")
                                       : QStringLiteral("Drag an MKV here, or select/paste a path..."));
    analyze_->setText(removing ? QStringLiteral("Analyze") : QStringLiteral("Analyze File"));

    // the chapter table only means something in the manual modes
    chaptersWidget_->setVisible(now == splitter::kManualChapters || now == splitter::kManualTimestamps);
    if (now == splitter::kManualChapters) chaptersLabel_->setText(QStringLiteral("Chapters (tick to split before):"));
    if (now == splitter::kManualTimestamps)
        chaptersLabel_->setText(QStringLiteral("Chapters (double-click to use a start time):"));
    applyChapterCheckMode();
}

void MkvSplitterPage::onPathsDropped(const QStringList &paths) {
    std::vector<std::string> given;
    for (const QString &p : paths) given.push_back(QFile::encodeName(p).toStdString());
    // always replaced: a log about the input before this one is stale now
    log_->setPlainText(qs(splitter::drop_notes(given, mode())));
}

void MkvSplitterPage::populateChapterTable(const splitter::MkvInfo *info) {
    chapterRows_.clear();
    if (info)
        if (auto rows = splitter::build_chapter_rows(*info)) chapterRows_ = std::move(*rows);
    populatingChapters_ = true;
    chapters_->setRowCount(0);
    for (const splitter::ChapterRow &chapter : chapterRows_) {
        const int row = chapters_->rowCount();
        chapters_->insertRow(row);
        auto *num = new QTableWidgetItem(QString::number(chapter.num));
        num->setData(Qt::UserRole, qs(chapter.start_str));
        chapters_->setItem(row, 0, num);
        chapters_->setItem(row, 1, new QTableWidgetItem(qs(chapter.start_str)));
        chapters_->setItem(row, 2, new QTableWidgetItem(QStringLiteral("%1 min").arg(chapter.duration_min, 0, 'f', 2)));
        chapters_->setItem(row, 3, new QTableWidgetItem(qs(chapter.title)));
    }
    populatingChapters_ = false;
    applyChapterCheckMode();
}

// A box to tick only in the chapters mode, and never on a chapter at 0:00.
void MkvSplitterPage::applyChapterCheckMode() {
    const bool checkable = mode() == splitter::kManualChapters;
    populatingChapters_ = true;
    for (std::size_t i = 0; i < chapterRows_.size(); i++) {
        QTableWidgetItem *item = chapters_->item(static_cast<int>(i), 0);
        if (!item) continue;
        const Qt::ItemFlags flags = item->flags() & ~Qt::ItemIsUserCheckable;
        if (checkable && chapterRows_[i].start_min > 0) {
            item->setFlags(flags | Qt::ItemIsUserCheckable);
            // the box is drawn only once the item holds a check state
            if (!item->data(Qt::CheckStateRole).isValid()) item->setCheckState(Qt::Unchecked);
        } else {
            item->setFlags(flags);
            item->setData(Qt::CheckStateRole, QVariant());
            if (checkable) item->setToolTip(QStringLiteral("Starts at 0:00 - mkvmerge never splits here."));
        }
    }
    populatingChapters_ = false;
}

void MkvSplitterPage::setAllChapterChecks(bool checked) {
    if (mode() != splitter::kManualChapters) return;
    populatingChapters_ = true;
    for (int row = 0; row < chapters_->rowCount(); row++) {
        QTableWidgetItem *item = chapters_->item(row, 0);
        if (item && (item->flags() & Qt::ItemIsUserCheckable))
            item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
    }
    populatingChapters_ = false;
    generateCommand();
}

std::vector<int> MkvSplitterPage::checkedChapters() const {
    std::vector<int> nums;
    for (int row = 0; row < chapters_->rowCount(); row++) {
        const QTableWidgetItem *item = chapters_->item(row, 0);
        if (!item || !(item->flags() & Qt::ItemIsUserCheckable) || item->checkState() != Qt::Checked) continue;
        bool ok = false;
        const int num = item->text().toInt(&ok);
        if (ok) nums.push_back(num);
    }
    return nums;
}

void MkvSplitterPage::startAnalysis() {
    const std::string path = QFile::encodeName(path_->text()).toStdString();
    if (path.empty() || !rtk::py::getsize(path)) {
        log_->setPlainText(QStringLiteral("Error: Please select a valid path."));
        return;
    }
    const std::string now = mode();

    if (rtk::py::isdir(path)) {
        if (now != splitter::kRemoveFromEnd) {
            log_->setPlainText(
                QStringLiteral("Error: Folder input is only supported in 'Remove Chapters from End' mode."));
            return;
        }
        const std::vector<std::string> files = splitter::mkv_files_in(path);
        if (files.empty()) {
            log_->setPlainText(QStringLiteral("Error: No MKV files found in the selected folder."));
            return;
        }
        startBatchAnalysis(files);
        return;
    }

    splitter::Params params;
    params.mode = now;
    params.min_duration = minDuration_->value();
    // the remove mode's own number goes in the same place
    params.num_episodes = now == splitter::kRemoveFromEnd ? chaptersFromEnd_->value() : numEpisodes_->value();
    if (now == splitter::kManualChapters) params.manual_chapters = checkedChapters();
    if (now == splitter::kManualTimestamps) params.manual_timestamps = utf8(timestamps_->text());

    log_->setPlainText(QStringLiteral("Analyzing, please wait..."));
    command_->clear();
    tracks_->setRowCount(0);
    populateChapterTable(nullptr);
    batchCommands_.clear();
    setControlsEnabled(false);

    const auto target = splitter::parse_target_duration(utf8(target_->text()));
    if (!target && now == splitter::kTimeBased) {
        log_->setPlainText(QStringLiteral("Error: %1").arg(qs(target.error().text)));
        setControlsEnabled(true);
        return;
    }
    params.target_duration = target ? *target : kDefaultTarget;

    analysis_.start(
        this,
        [this, path, params](const std::atomic<bool> &cancel, const Worker::Post &post) {
            auto info = splitter::get_mkv_info(path, &cancel);
            if (!info) {
                post([this, text = info.error().text] { log_->setPlainText(qs(text)); });
                return;
            }
            auto analysis = splitter::analyze_chapters(*info, params);
            if (!analysis) {
                post([this, text = analysis.error().text] { log_->setPlainText(qs(text)); });
                return;
            }
            post([this, info = std::move(*info), analysis = std::move(*analysis)] {
                info_ = info;
                splitPoints_ = analysis.split_points;
                batchCommands_.clear();
                log_->setPlainText(qs(analysis.log));
                populateTrackTable();
                populateChapterTable(&*info_);
                generateCommand();
            });
        },
        [this] { setControlsEnabled(true); });
}

void MkvSplitterPage::startBatchAnalysis(const std::vector<std::string> &files) {
    log_->setPlainText(QStringLiteral("Analyzing %1 MKV files, please wait...").arg(files.size()));
    command_->clear();
    tracks_->setRowCount(0);
    batchCommands_.clear();
    info_.reset();
    splitPoints_.clear();
    setControlsEnabled(false);
    const int remove = chaptersFromEnd_->value();
    analysis_.start(
        this,
        [this, files, remove](const std::atomic<bool> &cancel, const Worker::Post &post) {
            auto plan = splitter::analyze_batch(files, remove, &cancel);
            if (!plan) {
                post([this, text = plan.error().text] { log_->setPlainText(qs(text)); });
                return;
            }
            post([this, plan = std::move(*plan)] {
                batchCommands_ = plan.commands;
                log_->setPlainText(qs(plan.log));
                command_->setText(batchCommands_.empty()
                                      ? QString()
                                      : QStringLiteral("[Batch: %1 commands ready — click Execute to run all]")
                                            .arg(batchCommands_.size()));
            });
        },
        [this] { setControlsEnabled(true); });
}

void MkvSplitterPage::populateTrackTable() {
    tracks_->setRowCount(0);
    if (!info_) return;
    for (const splitter::TrackInfo &track : info_->tracks) {
        const int row = tracks_->rowCount();
        tracks_->insertRow(row);
        tracks_->setItem(row, 0, fixedItem(QString::number(track.id)));
        tracks_->setItem(row, 1, fixedItem(qs(rtk::py::capitalize_ascii(track.type))));
        tracks_->setItem(row, 2, fixedItem(qs(track.codec)));
        tracks_->setItem(row, 3, new QTableWidgetItem(qs(track.language))); // this one can be typed over
    }
}

void MkvSplitterPage::generateCommand() {
    if (!info_) return;
    // a language typed over in the table becomes a --language option
    std::vector<splitter::TrackMod> mods;
    for (int row = 0; row < tracks_->rowCount(); row++) {
        const QTableWidgetItem *idItem = tracks_->item(row, 0), *langItem = tracks_->item(row, 3);
        if (!idItem || !langItem) continue;
        bool ok = false;
        const qlonglong tid = idItem->text().toLongLong(&ok);
        if (!ok) continue;
        const std::string typed = rtk::py::strip(utf8(langItem->text()));
        std::string original = "und";
        for (const splitter::TrackInfo &track : info_->tracks)
            if (track.id == tid) {
                original = track.language;
                break;
            }
        if (typed != original) mods.push_back({tid, typed});
    }

    // The manual modes read the table and the box as they are now, so a tick
    // or a typed timestamp changes the command without another analysis.
    const std::string now = mode();
    std::vector<std::string> points = splitPoints_;
    if (now == splitter::kManualChapters) {
        points.clear();
        for (const int num : checkedChapters()) points.push_back(std::to_string(num));
    } else if (now == splitter::kManualTimestamps) {
        points.clear();
        const std::string text = rtk::py::strip(utf8(timestamps_->text()));
        if (!text.empty()) {
            const auto list = splitter::parse_timestamp_list(text);
            if (!list) {
                command_->setText(QString());
                command_->setPlaceholderText(qs(list.error().text));
                return;
            }
            points = list->stamps;
        }
    }
    command_->setPlaceholderText(QString());
    command_->setText(qs(splitter::generate_mkvmerge_command(QFile::encodeName(path_->text()).toStdString(), points,
                                                             mods, splitter::split_kind_for_mode(now))));
}

void MkvSplitterPage::executeCommand() {
    const auto append = [this](const Worker::Post &post) {
        return [this, post](const std::string &line) { post([this, line] { log_->appendPlainText(qs(line)); }); };
    };
    const auto finished = [this](int code) {
        log_->appendPlainText(QStringLiteral("\n--- EXECUTION FINISHED (Exit Code: %1) ---").arg(code));
        setControlsEnabled(true);
    };

    if (!batchCommands_.empty()) {
        log_->setPlainText(QStringLiteral("--- EXECUTING BATCH (%1 files) ---\n").arg(batchCommands_.size()));
        setControlsEnabled(false);
        const auto commands = batchCommands_;
        execution_.start(this,
                         [append, finished, commands](const std::atomic<bool> &cancel, const Worker::Post &post) {
                             if (const auto code = splitter::run_batch(commands, append(post), &cancel))
                                 post([finished, code] { finished(*code); });
                         },
                         {});
        return;
    }

    const std::string command = utf8(command_->text());
    if (command.empty()) {
        log_->setPlainText(
            QStringLiteral("No command to execute. Please analyze a file and generate a command first."));
        return;
    }
    log_->setPlainText(QStringLiteral("--- EXECUTING COMMAND ---\n%1\n\n").arg(qs(command)));
    setControlsEnabled(false);
    execution_.start(this,
                     [append, finished, command](const std::atomic<bool> &cancel, const Worker::Post &post) {
                         const auto ran = splitter::run_command_line(command, append(post), &cancel);
                         if (!ran) {
                             post([append, post, finished, text = ran.error().text] {
                                 append(post)(std::format("FATAL EXECUTION ERROR: {}", text));
                                 finished(-1);
                             });
                         } else if (*ran) {
                             post([finished, code = **ran] { finished(code); });
                         }
                     },
                     {});
}
