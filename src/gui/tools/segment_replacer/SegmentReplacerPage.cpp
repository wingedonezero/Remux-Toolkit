#include "tools/segment_replacer/SegmentReplacerPage.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include <QCheckBox>
#include <QComboBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "base/log.h"
#include "base/pyos.h"

namespace seg = rtk::segment_replacer;

namespace {

constexpr int kThumbWidth = 224, kThumbHeight = 126, kLookWidth = 480, kLookHeight = 270;
constexpr int kPathRole = Qt::UserRole, kFromRole = Qt::UserRole + 1, kToRole = Qt::UserRole + 2;
enum Column { kFile, kLookIn, kUse, kGoes };

QString qs(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}
std::string utf8(const QString &text) {
    return text.toUtf8().toStdString();
}
std::string bytes(const QString &path) {
    return QFile::encodeName(path).toStdString();
}
QString name(const std::string &path) {
    return QFile::decodeName(rtk::py::basename(path).c_str());
}

std::vector<std::string> dropped(const QMimeData *data) {
    std::vector<std::string> paths;
    for (const QUrl &url : data->urls())
        if (url.isLocalFile()) paths.push_back(bytes(url.toLocalFile()));
    return paths;
}

// A path box that takes a file dragged onto it.
class DropLineEdit : public QLineEdit {
  public:
    using QLineEdit::QLineEdit;

  protected:
    void dragEnterEvent(QDragEnterEvent *event) override {
        event->mimeData()->hasUrls() ? event->acceptProposedAction() : QLineEdit::dragEnterEvent(event);
    }
    void dragMoveEvent(QDragMoveEvent *event) override {
        event->mimeData()->hasUrls() ? event->acceptProposedAction() : QLineEdit::dragMoveEvent(event);
    }
    void dropEvent(QDropEvent *event) override {
        const auto paths = dropped(event->mimeData());
        if (paths.empty()) return QLineEdit::dropEvent(event);
        setText(QFile::decodeName(paths.front().c_str()));
        event->acceptProposedAction();
    }
};

// The list of scenes: takes files dropped on it.
class SceneList : public QTreeWidget {
  public:
    std::function<void(const std::vector<std::string> &)> onPaths;

  protected:
    void dragEnterEvent(QDragEnterEvent *event) override {
        if (event->mimeData()->hasUrls()) event->acceptProposedAction();
    }
    void dragMoveEvent(QDragMoveEvent *event) override {
        if (event->mimeData()->hasUrls()) event->acceptProposedAction();
    }
    void dropEvent(QDropEvent *event) override {
        event->acceptProposedAction();
        if (const auto paths = dropped(event->mimeData()); onPaths && !paths.empty()) onPaths(paths);
    }
};

QPixmap picture(const std::vector<std::uint8_t> &rgb, int width, int height) {
    if (rgb.empty()) return {};
    return QPixmap::fromImage(QImage(rgb.data(), width, height, width * 3, QImage::Format_RGB888).copy());
}

} // namespace

SegmentReplacerPage::SegmentReplacerPage(const ToolContext &context, QWidget *parent)
    : ToolPage(context, parent), settings_(context.settingsFile, {{"main_file", std::string()},
                                                                  {"scenes", std::vector<std::string>()},
                                                                  {"suffix", std::string(" (creditless)")},
                                                                  {"decode_check", true}}) {
    auto *layout = new QVBoxLayout(this);
    auto *intro = new QLabel(QStringLiteral("Puts creditless openings and endings into an episode, frame for frame. "
                                            "Where a scene goes is found from its pictures. Only video frames "
                                            "are swapped: the episode's audio, subtitles and chapters are kept whole. "
                                            "A new file is written; the originals are not touched."));
    intro->setWordWrap(true);
    layout->addWidget(intro);
    files_ = makeFiles();
    layout->addWidget(files_);

    auto *buttons = new QHBoxLayout;
    check_ = new QPushButton(QStringLiteral("Check"));
    check_->setToolTip(QStringLiteral(
        "Finds where each scene goes and reports, without writing anything: whether every frame pairs with the frame "
        "at\n"
        "its place, whether every picture change is on the same frame in both, whether black frames are at the same\n"
        "places, and whether the video can be cut there without re-encoding. The whole episode is looked through "
        "once,\n"
        "a minute or two, unless every scene is given the chapter to look in."));
    connect(check_, &QPushButton::clicked, this, [this] { startCheck(); });
    replace_ = new QPushButton(QStringLiteral("Replace"));
    replace_->setToolTip(QStringLiteral(
        "Makes the new file from the last check (only when nothing in it failed), with every scene of the list in it, "
        "then\n"
        "checks it against its sources. If any check fails, the new file is removed. Every track is first taken out "
        "of\n"
        "the episode into the app's temp folder (temp/segment_replacer); the new file is built there from those files\n"
        "alone, checked there, and only then moved beside the episode. Needs free space in the app's folder for the\n"
        "episode twice over; the work files are removed when done."));
    connect(replace_, &QPushButton::clicked, this, [this] { startReplace(); });
    stop_ = new QPushButton(QStringLiteral("Stop"));
    stop_->setToolTip(QStringLiteral("Stops the check or the replacement. A file that is half written is removed."));
    connect(stop_, &QPushButton::clicked, this, [this] {
        worker_.cancel();
        status_->setText(QStringLiteral("Stopping..."));
    });
    for (QPushButton *button : {check_, replace_, stop_}) buttons->addWidget(button);
    buttons->addSpacing(12);
    status_ = new QLabel(QStringLiteral("Choose the episode and add its creditless scenes, then Check."));
    buttons->addWidget(status_, 1);
    progress_ = new QProgressBar;
    progress_->setRange(0, 100);
    progress_->setValue(0);
    progress_->setFixedWidth(240);
    buttons->addWidget(progress_);
    layout->addLayout(buttons);

    tabs_ = new QTabWidget;
    findings_ = new QTableWidget(0, 4);
    findings_->setHorizontalHeaderLabels(
        {QStringLiteral("Result"), QStringLiteral("Of"), QStringLiteral("Check"), QStringLiteral("What was found")});
    for (const int column : {0, 2})
        findings_->horizontalHeader()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    findings_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
    findings_->setColumnWidth(1, 100);
    findings_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    findings_->verticalHeader()->setVisible(false);
    findings_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    findings_->setSelectionBehavior(QAbstractItemView::SelectRows);
    findings_->setWordWrap(true);
    findings_->setToolTip(QStringLiteral(
        "One row a check. Pass: as it should be. Info: worth knowing, not a problem. FAIL: the new file is not made\n"
        "(or, after writing, was removed)."));
    tabs_->addTab(findings_, QStringLiteral("Checks"));
    tabs_->addTab(makeDiffering(), QStringLiteral("What differs"));
    tabs_->addTab(makeJoins(), QStringLiteral("Joins"));
    layout->addWidget(tabs_, 1);

    for (const rtk::Error &problem : settings_.load()) rtk::log_error(problem);
    main_->setText(qs(settings_.text("main_file")));
    suffix_->setText(qs(settings_.text("suffix")));
    decodeCheck_->setChecked(settings_.flag("decode_check"));
    addScenes(settings_.list("scenes"));
    connect(main_, &QLineEdit::textChanged, this, [this] { stale(); });
    stale();
    setBusy(false);
}

QWidget *SegmentReplacerPage::makeFiles() {
    auto *box = new QGroupBox(QStringLiteral("Files"));
    auto *form = new QFormLayout(box);
    main_ = new DropLineEdit;
    main_->setPlaceholderText(QStringLiteral("The episode: drag an MKV here, or paste a path..."));
    main_->setToolTip(QStringLiteral("The file to work on (the episode). Its audio, subtitles and chapters are kept "
                                     "exactly as they are; only the video\n"
                                     "frames of the scenes are replaced. It is read, never changed."));
    auto *mainRow = new QHBoxLayout;
    mainRow->addWidget(main_, 1);
    auto *browse = new QPushButton(QStringLiteral("Browse..."));
    browse->setToolTip(QStringLiteral("Choose the episode."));
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString chosen = QFileDialog::getOpenFileName(this, QStringLiteral("Choose the episode"), main_->text(),
                                                            QStringLiteral("Matroska files (*.mkv)"));
        if (!chosen.isEmpty()) main_->setText(chosen);
    });
    mainRow->addWidget(browse);
    form->addRow(QStringLiteral("Episode:"), mainRow);

    auto *list = new SceneList;
    scenes_ = list;
    list->onPaths = [this](const std::vector<std::string> &paths) { addScenes(paths); };
    list->setAcceptDrops(true);
    list->setRootIsDecorated(false);
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list->setHeaderLabels({QStringLiteral("Scene file"), QStringLiteral("Look in"), QStringLiteral("Its chapters"),
                           QStringLiteral("Goes to")});
    list->header()->setStretchLastSection(false);
    list->header()->setSectionResizeMode(kFile, QHeaderView::Stretch);
    for (const int column : {kLookIn, kUse, kGoes}) list->header()->setSectionResizeMode(column, QHeaderView::Fixed);
    list->setColumnWidth(kLookIn, 120);
    list->setColumnWidth(kUse, 100);
    list->setColumnWidth(kGoes, 360);
    list->setTextElideMode(Qt::ElideMiddle);
    list->setFixedHeight(120);
    list->setToolTip(
        QStringLiteral("The creditless scenes to put in: drag them here. Only their video is used. Each has to be the "
                       "same kind of video as\n"
                       "the episode and the same scene, frame for frame. \"Goes to\" is filled in by Check."));
    auto *sceneRow = new QHBoxLayout;
    sceneRow->addWidget(list, 1);
    auto *side = new QVBoxLayout;
    const auto button = [&](const QString &text, const QString &tip, std::function<void()> action) {
        auto *made = new QPushButton(text);
        made->setToolTip(tip);
        connect(made, &QPushButton::clicked, this, [action = std::move(action)] { action(); });
        side->addWidget(made);
    };
    button(QStringLiteral("Add..."), QStringLiteral("Choose the creditless scenes to add."), [this] {
        std::vector<std::string> paths;
        for (const QString &path :
             QFileDialog::getOpenFileNames(this, QStringLiteral("Choose the creditless scenes"), main_->text(),
                                           QStringLiteral("Matroska files (*.mkv)")))
            paths.push_back(bytes(path));
        addScenes(paths);
    });
    button(QStringLiteral("Remove"), QStringLiteral("Takes the selected scenes off the list."), [this] {
        qDeleteAll(scenes_->selectedItems());
        stale();
    });
    side->addStretch(1);
    sceneRow->addLayout(side);
    form->addRow(QStringLiteral("Scenes:"), sceneRow);

    suffix_ = new QLineEdit;
    suffix_->setMaximumWidth(260);
    suffix_->setToolTip(QStringLiteral("Added to the episode's name for the new file: \"6.mkv\" with \" (creditless)\" "
                                       "becomes \"6 (creditless).mkv\", in the\n"
                                       "episode's folder. A file of that name already there is never written over."));
    auto *last = new QHBoxLayout;
    last->addWidget(suffix_);
    last->addSpacing(16);
    decodeCheck_ =
        new QCheckBox(QStringLiteral("After writing, also decode every frame and compare the pictures (some minutes)"));
    decodeCheck_->setToolTip(QStringLiteral(
        "The new file is always checked against its sources: frame count, every frame's time and stored picture data, "
        "the\n"
        "other tracks and the chapters. With this on, every frame of all the files is also decoded and the pictures\n"
        "compared: the strongest proof, at the cost of a few minutes."));
    last->addWidget(decodeCheck_);
    last->addStretch(1);
    form->addRow(QStringLiteral("New file's suffix:"), last);
    return box;
}

QWidget *SegmentReplacerPage::makeDiffering() {
    auto *panel = new QWidget;
    auto *layout = new QVBoxLayout(panel);
    auto *note = new QLabel(QStringLiteral("Every place where the episode and the scene are not the same picture. "
                                           "Credits are what is to go. An episode's title or a sign may be "
                                           "something to keep: select it and use a button below."));
    note->setWordWrap(true);
    layout->addWidget(note);
    differing_ = new QTableWidget(0, 4);
    differing_->setHorizontalHeaderLabels({QStringLiteral("Scene"), QStringLiteral("Time in the episode"),
                                           QStringLiteral("The episode"), QStringLiteral("The scene")});
    differing_->verticalHeader()->setVisible(false);
    differing_->verticalHeader()->setDefaultSectionSize(kLookHeight + 8);
    differing_->setColumnWidth(0, 90);
    differing_->setColumnWidth(1, 190);
    differing_->setColumnWidth(2, kLookWidth + 8);
    differing_->setColumnWidth(3, kLookWidth + 8);
    differing_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    differing_->setSelectionBehavior(QAbstractItemView::SelectRows);
    differing_->setSelectionMode(QAbstractItemView::SingleSelection);
    differing_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    differing_->setToolTip(
        QStringLiteral("One row a stretch of frames that differ, by the frame where it shows the most."));
    layout->addWidget(differing_, 1);
    auto *row = new QHBoxLayout;
    keepAfter_ = new QPushButton(QStringLiteral("Keep the episode from here on"));
    keepAfter_->setToolTip(QStringLiteral("The scene ends before the selected place: from there on the episode keeps "
                                          "its own frames (its title over the last\n"
                                          "seconds, say). The cut is made at the last frame before it where both files "
                                          "can be cut. Check again afterwards."));
    connect(keepAfter_, &QPushButton::clicked, this, [this] { keepOwn(true); });
    keepBefore_ = new QPushButton(QStringLiteral("Keep the episode up to here"));
    keepBefore_->setToolTip(
        QStringLiteral("The scene starts after the selected place: up to there the episode keeps its own frames. The "
                       "cut is made at the\n"
                       "first frame after it where both files can be cut. Check again afterwards."));
    connect(keepBefore_, &QPushButton::clicked, this, [this] { keepOwn(false); });
    auto *whole = new QPushButton(QStringLiteral("Put the whole scenes in"));
    whole->setToolTip(QStringLiteral("Takes back what the two buttons did, for every scene. Check again afterwards."));
    connect(whole, &QPushButton::clicked, this, [this] {
        if (worker_.running()) return;
        for (int i = 0; i < scenes_->topLevelItemCount(); i++) {
            scenes_->topLevelItem(i)->setData(0, kFromRole, QVariant());
            scenes_->topLevelItem(i)->setData(0, kToRole, QVariant());
        }
        stale();
    });
    for (QPushButton *button : {keepAfter_, keepBefore_, whole}) row->addWidget(button);
    row->addStretch(1);
    layout->addLayout(row);
    return panel;
}

QWidget *SegmentReplacerPage::makeJoins() {
    auto *panel = new QWidget;
    auto *layout = new QVBoxLayout(panel);
    joinsOf_ = new QComboBox;
    joinsOf_->setToolTip(QStringLiteral("Which scene's joins are shown."));
    connect(joinsOf_, &QComboBox::currentIndexChanged, this, [this] { showJoins(); });
    layout->addWidget(joinsOf_);
    auto *row = new QHBoxLayout;
    for (const char *caption : {"Episode: last frame before", "Episode: first frame replaced", "Scene: first frame",
                                "Episode: last frame replaced", "Scene: last frame", "Episode: first frame after"}) {
        auto *cell = new QVBoxLayout;
        auto *label = new QLabel;
        label->setFixedSize(kThumbWidth, kThumbHeight);
        label->setFrameShape(QFrame::Box);
        label->setAlignment(Qt::AlignCenter);
        label->setToolTip(QStringLiteral("The frames either side of both joins. The scene's first frame should be the "
                                         "same picture as the first frame\n"
                                         "replaced (without the credits), and likewise the last."));
        auto *text = new QLabel(QString::fromLatin1(caption));
        text->setAlignment(Qt::AlignCenter);
        cell->addWidget(label);
        cell->addWidget(text);
        row->addLayout(cell);
        pictures_.push_back(label);
    }
    row->addStretch(1);
    layout->addLayout(row);
    layout->addStretch(1);
    return panel;
}

// ---- the scenes ----

void SegmentReplacerPage::addScenes(const std::vector<std::string> &paths) {
    for (const std::string &path : paths) {
        bool listed = false;
        for (int i = 0; i < scenes_->topLevelItemCount(); i++)
            listed |= scenes_->topLevelItem(i)->data(0, kPathRole).toByteArray().toStdString() == path;
        if (listed || path.empty()) continue;
        auto *item = new QTreeWidgetItem(scenes_);
        item->setText(kFile, name(path));
        item->setToolTip(kFile, QFile::decodeName(path.c_str()));
        item->setData(0, kPathRole, QByteArray(path.data(), static_cast<qsizetype>(path.size())));
        auto *lookIn = new QSpinBox;
        lookIn->setRange(0, 999);
        lookIn->setSpecialValueText(QStringLiteral("whole episode"));
        lookIn->setPrefix(QStringLiteral("chapter "));
        lookIn->setToolTip(QStringLiteral(
            "Where the scene is looked for. \"whole episode\": anywhere, which is right for nearly everything.\n"
            "A chapter: only in and around it, which is quicker; the scene then has to cover all the chapter shows."));
        connect(lookIn, &QSpinBox::valueChanged, this, [this] { stale(); });
        scenes_->setItemWidget(item, kLookIn, lookIn);
        auto *use = new QLineEdit;
        use->setPlaceholderText(QStringLiteral("all"));
        use->setToolTip(QStringLiteral("Which chapters of the scene's file are used, as 1 or 1-2. Empty: all of it, "
                                       "which is right for nearly everything: black\n"
                                       "before and after the scene is left out by itself."));
        connect(use, &QLineEdit::textChanged, this, [this] { stale(); });
        scenes_->setItemWidget(item, kUse, use);
    }
    stale();
}

void SegmentReplacerPage::sceneChanged(QTreeWidgetItem *item, bool goesTo) {
    const QVariant from = item->data(0, kFromRole), to = item->data(0, kToRole);
    QString kept;
    const auto clock = [](const QVariant &ms) {
        const qint64 at = ms.toLongLong();
        return QStringLiteral("%1:%2.%3")
            .arg(at / 60000)
            .arg(at / 1000 % 60, 2, 10, QLatin1Char('0'))
            .arg(at % 1000, 3, 10, QLatin1Char('0'));
    };
    if (from.isValid()) kept += QStringLiteral("  from %1 on only").arg(clock(from));
    if (to.isValid()) kept += QStringLiteral("  ends before %1").arg(clock(to));
    QString text = QStringLiteral("(Check finds it)") + kept;
    const int at = scenes_->indexOfTopLevelItem(item);
    if (goesTo && report_ && at >= 0 && static_cast<std::size_t>(at) < report_->parts.size()) {
        const seg::Placed &p = report_->parts[static_cast<std::size_t>(at)];
        text = p.main_end > p.main_first ? QStringLiteral("%1 to %2%3")
                                               .arg(qs(seg::frame_time(report_->main, p.main_first)),
                                                    qs(seg::frame_time(report_->main, p.main_end)),
                                                    p.ready ? QString() : QStringLiteral("  (FAIL)"))
                                         : QStringLiteral("nowhere (see Checks)");
    }
    item->setText(
        kFile, QStringLiteral("%1.  %2").arg(at + 1).arg(name(item->data(0, kPathRole).toByteArray().toStdString())));
    item->setText(kGoes, text);
    item->setToolTip(kGoes, text);
}

void SegmentReplacerPage::stale() {
    report_.reset();
    if (!replace_) return; // the page is still being made
    replace_->setEnabled(false);
    for (int i = 0; i < scenes_->topLevelItemCount(); i++) sceneChanged(scenes_->topLevelItem(i), false);
}

void SegmentReplacerPage::keepOwn(bool after) {
    if (worker_.running()) return;
    const int row = differing_->currentRow();
    const QTableWidgetItem *cell = row >= 0 ? differing_->item(row, 1) : nullptr;
    if (!cell) {
        status_->setText(QStringLiteral("Select one of the places first."));
        return;
    }
    QTreeWidgetItem *scene = scenes_->topLevelItem(differing_->item(row, 0)->data(Qt::UserRole).toInt());
    if (!scene) return;
    scene->setData(0, after ? kToRole : kFromRole, cell->data(after ? Qt::UserRole : Qt::UserRole + 1));
    stale();
    status_->setText(QStringLiteral("The episode will keep its own frames there. Check again."));
}

// ---- the work ----

void SegmentReplacerPage::saveSettings() {
    std::vector<std::string> scenes;
    for (int i = 0; i < scenes_->topLevelItemCount(); i++)
        scenes.push_back(scenes_->topLevelItem(i)->data(0, kPathRole).toByteArray().toStdString());
    settings_.set("main_file", utf8(main_->text()));
    settings_.set("scenes", scenes);
    settings_.set("suffix", utf8(suffix_->text()));
    settings_.set("decode_check", decodeCheck_->isChecked());
    if (auto r = settings_.save(); !r) rtk::log_error(r.error());
}

void SegmentReplacerPage::shutdown() {
    worker_.stop(); // what runs is stopped, a half-written file removed
}

seg::Request SegmentReplacerPage::request() const {
    seg::Request r;
    r.main_file = bytes(main_->text().trimmed());
    for (int i = 0; i < scenes_->topLevelItemCount(); i++) {
        QTreeWidgetItem *item = scenes_->topLevelItem(i);
        seg::Part part;
        part.file = item->data(0, kPathRole).toByteArray().toStdString();
        part.chapter = static_cast<QSpinBox *>(scenes_->itemWidget(item, kLookIn))->value();
        const QString use = static_cast<QLineEdit *>(scenes_->itemWidget(item, kUse))->text().trimmed();
        part.use_first = use.section(QLatin1Char('-'), 0, 0).trimmed().toInt();
        part.use_last =
            use.contains(QLatin1Char('-')) ? use.section(QLatin1Char('-'), 1).trimmed().toInt() : part.use_first;
        if (const QVariant from = item->data(0, kFromRole); from.isValid()) part.from_ms = from.toLongLong();
        if (const QVariant to = item->data(0, kToRole); to.isValid()) part.to_ms = to.toLongLong();
        r.parts.push_back(std::move(part));
    }
    r.suffix = utf8(suffix_->text());
    r.decode_check = decodeCheck_->isChecked();
    r.temp_folder = context().tempFolder;
    return r;
}

void SegmentReplacerPage::setBusy(bool busy) {
    check_->setEnabled(!busy);
    replace_->setEnabled(!busy && report_ && report_->ready);
    stop_->setEnabled(busy);
    files_->setEnabled(!busy);
    keepAfter_->setEnabled(!busy);
    keepBefore_->setEnabled(!busy);
}

void SegmentReplacerPage::addFindings(const QString &of, const std::vector<seg::Finding> &findings) {
    for (const seg::Finding &f : findings) {
        const int row = findings_->rowCount();
        findings_->insertRow(row);
        const bool pass = f.verdict == seg::Verdict::Pass, fail = f.verdict == seg::Verdict::Fail;
        auto *verdict = new QTableWidgetItem(pass   ? QStringLiteral("Pass")
                                             : fail ? QStringLiteral("FAIL")
                                                    : QStringLiteral("Info"));
        verdict->setForeground(pass   ? QColor(0x2e, 0x9b, 0x3f)
                               : fail ? QColor(0xe0, 0x30, 0x30)
                                      : QColor(0x4a, 0x90, 0xd9));
        QFont bold = verdict->font();
        bold.setBold(true);
        verdict->setFont(bold);
        findings_->setItem(row, 0, verdict);
        auto *file = new QTableWidgetItem(of);
        file->setToolTip(of);
        findings_->setItem(row, 1, file);
        findings_->setItem(row, 2, new QTableWidgetItem(qs(f.name)));
        auto *text = new QTableWidgetItem(qs(f.text));
        text->setToolTip(qs(f.text));
        findings_->setItem(row, 3, text);
    }
    findings_->resizeRowsToContents();
}

void SegmentReplacerPage::startCheck() {
    if (worker_.running()) return;
    const seg::Request r = request();
    if (r.main_file.empty() || r.parts.empty()) {
        status_->setText(QStringLiteral("Choose the episode and add at least one scene first."));
        return;
    }
    stale();
    findings_->setRowCount(0);
    differing_->setRowCount(0);
    joins_.clear();
    joinsOf_->clear();
    showJoins();
    setBusy(true);
    worker_.start(
        this,
        [this, r](const std::atomic<bool> &cancel, const Worker::Post &post) {
            auto found = seg::check(
                r,
                [&](const std::string &what, int percent) {
                    post([this, what, percent] {
                        status_->setText(qs(what));
                        progress_->setValue(percent);
                    });
                },
                &cancel);
            if (!found) {
                post([this, text = found.error().text] {
                    addFindings(QString(), {{"Reading the files", seg::Verdict::Fail, text}});
                    status_->setText(qs(text));
                });
                return;
            }
            const auto report = std::make_shared<const seg::Report>(std::move(*found));
            post([this, report] {
                report_ = *report;
                addFindings(QStringLiteral("the episode"), report->findings);
                for (std::size_t i = 0; i < report->parts.size(); i++) {
                    addFindings(QStringLiteral("Scene %1").arg(i + 1), report->parts[i].findings);
                    sceneChanged(scenes_->topLevelItem(static_cast<int>(i)), true);
                }
                status_->setText(report->ready ? QStringLiteral("Everything checks out. Getting the pictures...")
                                               : QStringLiteral("Not possible as it is: see the rows marked FAIL."));
            });
            // the pictures to look at, as they come
            for (std::size_t i = 0; i < report->parts.size() && !cancel; i++) {
                const seg::Placed &p = report->parts[i];
                if (p.main_end <= p.main_first) continue;
                const std::pair<const seg::FileInfo *, int> wanted[6] = {
                    {&report->main, p.main_first - 1},       {&report->main, p.main_first},
                    {&p.replacement, p.replacement_first},   {&report->main, p.main_end - 1},
                    {&p.replacement, p.replacement_end - 1}, {&report->main, p.main_end}};
                std::vector<std::vector<std::uint8_t>> six;
                for (const auto &[file, frame] : wanted)
                    six.push_back(seg::frame_picture(*file, frame, kThumbWidth, kThumbHeight, &cancel));
                post([this, i, six = std::move(six),
                      scene = QStringLiteral("Scene %1:  %2").arg(i + 1).arg(name(p.replacement.path))] {
                    joins_.resize(std::max(joins_.size(), i + 1));
                    joins_[i] = six;
                    joinsOf_->addItem(scene, static_cast<int>(i));
                });
                for (const seg::Stretch &s : p.differing) {
                    if (cancel) break;
                    auto mine =
                        seg::frame_picture(report->main, p.main_first + s.clearest, kLookWidth, kLookHeight, &cancel);
                    auto theirs = seg::frame_picture(p.replacement, p.replacement_first + s.clearest, kLookWidth,
                                                     kLookHeight, &cancel);
                    post([this, report, i, s, mine = std::move(mine), theirs = std::move(theirs)] {
                        const seg::Placed &of = report->parts[i];
                        const int row = differing_->rowCount();
                        differing_->insertRow(row);
                        auto *scene = new QTableWidgetItem(QStringLiteral("Scene %1").arg(i + 1));
                        scene->setToolTip(name(of.replacement.path));
                        scene->setData(Qt::UserRole, static_cast<int>(i));
                        differing_->setItem(row, 0, scene);
                        auto *time =
                            new QTableWidgetItem(QStringLiteral("%1\nto %2\n\n%3 frames")
                                                     .arg(qs(seg::frame_time(report->main, of.main_first + s.first)),
                                                          qs(seg::frame_time(report->main, of.main_first + s.last + 1)))
                                                     .arg(s.last - s.first + 1));
                        // (a little wider than what was seen: it fades in and out)
                        const auto ms = [&](int frame) {
                            return static_cast<qlonglong>(report->main.shown_ms[static_cast<std::size_t>(std::clamp(
                                of.main_first + frame, 0, static_cast<int>(report->main.shown_ms.size()) - 1))]);
                        };
                        time->setData(Qt::UserRole, ms(s.first - 3));
                        time->setData(Qt::UserRole + 1, ms(s.last + 4));
                        differing_->setItem(row, 1, time);
                        int column = 2;
                        for (const auto *rgb : {&mine, &theirs}) {
                            auto *label = new QLabel;
                            label->setAlignment(Qt::AlignCenter);
                            label->setPixmap(picture(*rgb, kLookWidth, kLookHeight));
                            differing_->setCellWidget(row, column++, label);
                        }
                    });
                }
            }
            post([this, ready = report->ready] {
                if (ready)
                    status_->setText(QStringLiteral(
                        "Everything checks out. Look at \"What differs\", then Replace makes the new file."));
                progress_->setValue(100);
            });
        },
        [this] { setBusy(false); });
}

void SegmentReplacerPage::showJoins() {
    const int at = joinsOf_->currentIndex() >= 0 ? joinsOf_->currentData().toInt() : -1;
    for (std::size_t i = 0; i < pictures_.size(); i++) {
        const bool have =
            at >= 0 && static_cast<std::size_t>(at) < joins_.size() && i < joins_[static_cast<std::size_t>(at)].size();
        const QPixmap shown =
            have ? picture(joins_[static_cast<std::size_t>(at)][i], kThumbWidth, kThumbHeight) : QPixmap();
        if (shown.isNull())
            pictures_[i]->setText(have ? QStringLiteral("(no frame)") : QString());
        else
            pictures_[i]->setPixmap(shown);
    }
}

void SegmentReplacerPage::startReplace() {
    if (worker_.running() || !report_ || !report_->ready) return;
    const seg::Request r = request();
    const auto report = std::make_shared<const seg::Report>(*report_);
    tabs_->setCurrentIndex(0);
    setBusy(true);
    worker_.start(
        this,
        [this, r, report](const std::atomic<bool> &cancel, const Worker::Post &post) {
            const auto outcome = seg::replace(
                r, *report,
                [&](const std::string &what, int percent) {
                    post([this, what, percent] {
                        status_->setText(qs(what));
                        progress_->setValue(percent);
                    });
                },
                &cancel);
            post([this, outcome] {
                const QString of = QStringLiteral("the new file");
                if (!outcome) {
                    addFindings(of, {{"Replacing", seg::Verdict::Fail, outcome.error().text}});
                    status_->setText(QStringLiteral("Nothing was made."));
                    return;
                }
                addFindings(of, outcome->findings);
                findings_->scrollToBottom();
                if (outcome->ok) {
                    status_->setText(QStringLiteral("Done: %1").arg(name(outcome->output)));
                    QMessageBox::information(this, QStringLiteral("Done"),
                                             QStringLiteral("The new file was written and passed every check:\n%1")
                                                 .arg(QFile::decodeName(outcome->output.c_str())));
                } else {
                    status_->setText(QStringLiteral("The new file failed a check and was removed."));
                    QMessageBox::warning(
                        this, QStringLiteral("Failed"),
                        QStringLiteral("The new file failed a check and was removed. See the rows marked FAIL."));
                }
            });
        },
        [this] { setBusy(false); });
}
