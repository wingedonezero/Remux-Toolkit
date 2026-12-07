#include "tools/segment_replacer/SegmentReplacerPage.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>

#include <QCheckBox>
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
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "base/log.h"
#include "base/pyos.h"

namespace seg = rtk::segment_replacer;

namespace {

constexpr int kThumbWidth = 224, kThumbHeight = 126;

QString qs(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}
std::string utf8(const QString &text) {
    return text.toUtf8().toStdString();
}

// A path box that takes a file dragged onto it.
class DropLineEdit : public QLineEdit {
  public:
    using QLineEdit::QLineEdit;

  protected:
    void dragEnterEvent(QDragEnterEvent *event) override {
        if (event->mimeData()->hasUrls())
            event->acceptProposedAction();
        else
            QLineEdit::dragEnterEvent(event);
    }
    void dragMoveEvent(QDragMoveEvent *event) override {
        if (event->mimeData()->hasUrls())
            event->acceptProposedAction();
        else
            QLineEdit::dragMoveEvent(event);
    }
    void dropEvent(QDropEvent *event) override {
        for (const QUrl &url : event->mimeData()->urls())
            if (url.isLocalFile()) {
                setText(url.toLocalFile());
                event->acceptProposedAction();
                return;
            }
        QLineEdit::dropEvent(event);
    }
};

QWidget *fileRow(QLineEdit *box, QWidget *parent, const QString &title, const QString &tip) {
    auto *row = new QWidget;
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *browse = new QPushButton(QStringLiteral("Browse..."));
    browse->setToolTip(tip);
    QObject::connect(browse, &QPushButton::clicked, parent, [box, parent, title] {
        const QString chosen =
            QFileDialog::getOpenFileName(parent, title, QString(), QStringLiteral("Matroska files (*.mkv)"));
        if (!chosen.isEmpty()) box->setText(chosen);
    });
    layout->addWidget(box, 1);
    layout->addWidget(browse);
    return row;
}

} // namespace

SegmentReplacerPage::SegmentReplacerPage(const ToolContext &context, QWidget *parent)
    : ToolPage(context, parent), settings_(context.settingsFile, {{"main_file", std::string()},
                                                                  {"replacement_file", std::string()},
                                                                  {"main_chapter", std::int64_t{1}},
                                                                  {"replacement_first", std::int64_t{1}},
                                                                  {"replacement_last", std::int64_t{1}},
                                                                  {"suffix", std::string(" (creditless)")},
                                                                  {"decode_check", true}}) {
    auto *layout = new QVBoxLayout(this);

    auto *intro = new QLabel(QStringLiteral("Replaces one chapter of a file's video with the same scene from another "
                                            "file (a creditless ending, for one), frame for frame. "
                                            "Only video frames are swapped: the main file's audio, subtitles and "
                                            "chapters are kept whole. A new file is written; the "
                                            "originals are not touched."));
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto *files = new QGroupBox(QStringLiteral("Files"));
    auto *form = new QFormLayout(files);
    main_ = new DropLineEdit;
    main_->setPlaceholderText(QStringLiteral("The episode: drag an MKV here, or paste a path..."));
    main_->setToolTip(QStringLiteral(
        "The file to work on (the episode). Its audio, subtitles and chapters are kept exactly as they are;\n"
        "only the video frames of one chapter are replaced. It is read, never changed."));
    form->addRow(QStringLiteral("Main file:"), fileRow(main_, this, QStringLiteral("Choose the main file"),
                                                       QStringLiteral("Choose the main file (the episode).")));
    chapter_ = new QSpinBox;
    chapter_->setRange(1, 999);
    chapter_->setMaximumWidth(80);
    chapter_->setToolTip(QStringLiteral(
        "The chapter of the main file whose video is replaced, counted from 1.\n"
        "The stretch runs from this chapter's mark to the next chapter's mark (or the end of the file).\n"
        "Black frames at its edges that the replacement has nothing for stay the main file's own.\n"
        "Check shows the exact frames and times it works out."));
    form->addRow(QStringLiteral("Chapter to replace:"), chapter_);

    replacement_ = new DropLineEdit;
    replacement_->setPlaceholderText(QStringLiteral("The clean scene: drag an MKV here, or paste a path..."));
    replacement_->setToolTip(QStringLiteral(
        "The file the new frames come from (the creditless scene). Only its video is used; its audio is ignored.\n"
        "It must be the same kind of video, and have every picture of the chapter it replaces. Where in it the scene\n"
        "starts is worked out from the pictures: black before or after the scene is left out."));
    form->addRow(QStringLiteral("Replacement file:"),
                 fileRow(replacement_, this, QStringLiteral("Choose the replacement file"),
                         QStringLiteral("Choose the replacement file (the creditless scene).")));
    auto *use = new QWidget;
    auto *useLayout = new QHBoxLayout(use);
    useLayout->setContentsMargins(0, 0, 0, 0);
    useFirst_ = new QSpinBox;
    useFirst_->setRange(1, 999);
    useLast_ = new QSpinBox;
    useLast_->setRange(1, 999);
    const QString useTip =
        QStringLiteral("Which of the replacement file's chapters to use, first to last, counted from 1.\n"
                       "Chapters outside this range are left out (a second of black after the scene, for one).\n"
                       "A replacement file without chapters is used whole, whatever is set here.");
    useFirst_->setToolTip(useTip);
    useLast_->setToolTip(useTip);
    useLayout->addWidget(useFirst_);
    useLayout->addWidget(new QLabel(QStringLiteral("to")));
    useLayout->addWidget(useLast_);
    useLayout->addStretch(1);
    form->addRow(QStringLiteral("Use its chapters:"), use);

    suffix_ = new QLineEdit;
    suffix_->setToolTip(
        QStringLiteral("Added to the main file's name for the new file: \"6.mkv\" with \" (creditless)\" becomes \"6 "
                       "(creditless).mkv\",\n"
                       "in the main file's folder. A file of that name already there is never written over."));
    form->addRow(QStringLiteral("New file's suffix:"), suffix_);
    decodeCheck_ =
        new QCheckBox(QStringLiteral("After writing, also decode every frame and compare the pictures (some minutes)"));
    decodeCheck_->setToolTip(QStringLiteral(
        "The new file is always checked against its sources: frame count, every frame's time and stored picture data,\n"
        "the other tracks and the chapters. With this on, every frame of all three files is also decoded and the\n"
        "pictures compared: the strongest proof, at the cost of a few minutes."));
    form->addRow(QString(), decodeCheck_);
    layout->addWidget(files);

    auto *buttons = new QHBoxLayout;
    check_ = new QPushButton(QStringLiteral("Check"));
    check_->setToolTip(QStringLiteral(
        "Reads both files and reports, without writing anything: where in the chapter the replacement's frames sit "
        "(found\n"
        "from the pictures), whether every frame pairs with the frame at its place, whether the first and last frames "
        "line\n"
        "up, whether black frames are at the same places in both, and whether the video can be cut there without\n"
        "re-encoding. Takes about as long as decoding the chapter twice."));
    connect(check_, &QPushButton::clicked, this, [this] { startCheck(); });
    replace_ = new QPushButton(QStringLiteral("Replace"));
    replace_->setToolTip(QStringLiteral(
        "Makes the new file from the last check (only when nothing in it failed), then checks the new file against\n"
        "the two sources. If any check fails, the new file is removed. Every track is first taken out of the main\n"
        "file into the app's temp folder (temp/segment_replacer); the new file is built there from those files\n"
        "alone, checked there, and only then moved beside the main file. Needs free space in the app's folder for\n"
        "the main file twice over (the work files and the new file); the work files are removed when done."));
    replace_->setEnabled(false);
    connect(replace_, &QPushButton::clicked, this, [this] { startReplace(); });
    stop_ = new QPushButton(QStringLiteral("Stop"));
    stop_->setToolTip(QStringLiteral("Stops the check or the replacement. A file that is half written is removed."));
    stop_->setEnabled(false);
    connect(stop_, &QPushButton::clicked, this, [this] {
        worker_.cancel();
        status_->setText(QStringLiteral("Stopping..."));
    });
    buttons->addWidget(check_);
    buttons->addWidget(replace_);
    buttons->addWidget(stop_);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    findings_ = new QTableWidget(0, 3);
    findings_->setHorizontalHeaderLabels(
        {QStringLiteral("Result"), QStringLiteral("Check"), QStringLiteral("What was found")});
    findings_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    findings_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    findings_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    findings_->verticalHeader()->setVisible(false);
    findings_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    findings_->setSelectionBehavior(QAbstractItemView::SelectRows);
    findings_->setWordWrap(true);
    findings_->setToolTip(QStringLiteral(
        "One row a check. Pass: as it should be. Note: worth knowing, not a problem. FAIL: the replacement is not\n"
        "made (or, after writing, the new file was removed). Hover a row to read it whole."));
    layout->addWidget(findings_, 1);

    // the frames at the two joins, to look at
    auto *pictures = new QGroupBox(QStringLiteral("The frames at the joins (after Check)"));
    pictures->setToolTip(QStringLiteral(
        "The frames either side of each join, as small pictures. The replacement's first frame should be the same\n"
        "picture as the first frame replaced (without the credits), and likewise the last."));
    auto *picturesLayout = new QHBoxLayout(pictures);
    const char *const captions[6] = {"Main: last frame before",  "Main: first frame replaced",
                                     "Replacement: first frame", "Main: last frame replaced",
                                     "Replacement: last frame",  "Main: first frame after"};
    for (const char *caption : captions) {
        auto *cell = new QVBoxLayout;
        auto *picture = new QLabel;
        picture->setFixedSize(kThumbWidth, kThumbHeight);
        picture->setFrameShape(QFrame::Box);
        picture->setAlignment(Qt::AlignCenter);
        auto *text = new QLabel(QString::fromLatin1(caption));
        text->setAlignment(Qt::AlignCenter);
        text->setWordWrap(true);
        cell->addWidget(picture);
        cell->addWidget(text);
        picturesLayout->addLayout(cell);
        pictures_.push_back(picture);
        captions_.push_back(text);
    }
    picturesLayout->addStretch(1);
    layout->addWidget(pictures);

    auto *statusRow = new QHBoxLayout;
    status_ = new QLabel(QStringLiteral("Choose the two files and the chapter, then Check."));
    progress_ = new QProgressBar;
    progress_->setRange(0, 100);
    progress_->setFixedWidth(260);
    statusRow->addWidget(status_, 1);
    statusRow->addWidget(progress_);
    layout->addLayout(statusRow);

    for (const rtk::Error &problem : settings_.load()) rtk::log_error(problem);
    main_->setText(qs(settings_.text("main_file")));
    replacement_->setText(qs(settings_.text("replacement_file")));
    chapter_->setValue(static_cast<int>(settings_.whole("main_chapter")));
    useFirst_->setValue(static_cast<int>(settings_.whole("replacement_first")));
    useLast_->setValue(static_cast<int>(settings_.whole("replacement_last")));
    suffix_->setText(qs(settings_.text("suffix")));
    decodeCheck_->setChecked(settings_.flag("decode_check"));

    // a check stands for the files and numbers it was made with
    const auto stale = [this] {
        report_.reset();
        replace_->setEnabled(false);
    };
    connect(main_, &QLineEdit::textChanged, this, stale);
    connect(replacement_, &QLineEdit::textChanged, this, stale);
    for (QSpinBox *box : {chapter_, useFirst_, useLast_}) connect(box, &QSpinBox::valueChanged, this, stale);
}

void SegmentReplacerPage::saveSettings() {
    settings_.set("main_file", utf8(main_->text()));
    settings_.set("replacement_file", utf8(replacement_->text()));
    settings_.set("main_chapter", std::int64_t{chapter_->value()});
    settings_.set("replacement_first", std::int64_t{useFirst_->value()});
    settings_.set("replacement_last", std::int64_t{useLast_->value()});
    settings_.set("suffix", utf8(suffix_->text()));
    settings_.set("decode_check", decodeCheck_->isChecked());
    if (auto r = settings_.save(); !r) rtk::log_error(r.error());
}

void SegmentReplacerPage::shutdown() {
    worker_.stop(); // what runs is stopped, a half-written file removed
}

seg::Request SegmentReplacerPage::request() const {
    seg::Request r;
    r.main_file = QFile::encodeName(main_->text().trimmed()).toStdString();
    r.replacement_file = QFile::encodeName(replacement_->text().trimmed()).toStdString();
    r.main_chapter = chapter_->value();
    r.replacement_first = useFirst_->value();
    r.replacement_last = useLast_->value();
    r.suffix = utf8(suffix_->text());
    r.decode_check = decodeCheck_->isChecked();
    r.temp_folder = context().tempFolder;
    return r;
}

void SegmentReplacerPage::setBusy(bool busy) {
    check_->setEnabled(!busy);
    replace_->setEnabled(!busy && report_ && report_->ready);
    stop_->setEnabled(busy);
    for (QWidget *w :
         std::initializer_list<QWidget *>{main_, replacement_, chapter_, useFirst_, useLast_, suffix_, decodeCheck_})
        w->setEnabled(!busy);
}

void SegmentReplacerPage::showFindings(const std::vector<seg::Finding> &findings, bool clear) {
    if (clear) findings_->setRowCount(0);
    for (const seg::Finding &f : findings) {
        const int row = findings_->rowCount();
        findings_->insertRow(row);
        const bool pass = f.verdict == seg::Verdict::Pass, fail = f.verdict == seg::Verdict::Fail;
        auto *verdict = new QTableWidgetItem(pass   ? QStringLiteral("Pass")
                                             : fail ? QStringLiteral("FAIL")
                                                    : QStringLiteral("Note"));
        verdict->setForeground(pass ? Qt::darkGreen : fail ? Qt::red : Qt::darkYellow);
        QFont bold = verdict->font();
        bold.setBold(true);
        verdict->setFont(bold);
        findings_->setItem(row, 0, verdict);
        findings_->setItem(row, 1, new QTableWidgetItem(qs(f.name)));
        auto *text = new QTableWidgetItem(qs(f.text));
        text->setToolTip(qs(f.text));
        findings_->setItem(row, 2, text);
    }
    findings_->resizeRowsToContents();
}

void SegmentReplacerPage::startCheck() {
    if (worker_.running()) return;
    const seg::Request r = request();
    if (r.main_file.empty() || r.replacement_file.empty()) {
        status_->setText(QStringLiteral("Choose both files first."));
        return;
    }
    report_.reset();
    findings_->setRowCount(0);
    for (QLabel *picture : pictures_) picture->clear();
    setBusy(true);
    const auto progress = [this](const Worker::Post &post) {
        return [this, post](const std::string &what, int percent) {
            post([this, what, percent] {
                status_->setText(qs(what));
                progress_->setValue(percent);
            });
        };
    };
    worker_.start(
        this,
        [this, r, progress](const std::atomic<bool> &cancel, const Worker::Post &post) {
            auto report = seg::check(r, progress(post), &cancel);
            if (!report) {
                post([this, text = report.error().text] {
                    showFindings({{"Reading the files", seg::Verdict::Fail, text}}, true);
                });
                return;
            }
            // the frames at the joins, as small pictures
            std::vector<std::vector<std::uint8_t>> thumbs;
            if (report->main_end > report->main_first) {
                const std::pair<const seg::FileInfo *, int> wanted[6] = {
                    {&report->main, report->main_first - 1},
                    {&report->main, report->main_first},
                    {&report->replacement, report->replacement_first},
                    {&report->main, report->main_end - 1},
                    {&report->replacement, report->replacement_end - 1},
                    {&report->main, report->main_end}};
                for (const auto &[file, frame] : wanted)
                    thumbs.push_back(seg::frame_picture(*file, frame, kThumbWidth, kThumbHeight, &cancel));
            }
            post([this, report = std::move(*report), thumbs = std::move(thumbs)] {
                showFindings(report.findings, true);
                for (std::size_t i = 0; i < thumbs.size() && i < pictures_.size(); i++) {
                    if (thumbs[i].empty()) {
                        pictures_[i]->setText(QStringLiteral("(no frame)"));
                        continue;
                    }
                    const QImage image(thumbs[i].data(), kThumbWidth, kThumbHeight, kThumbWidth * 3,
                                       QImage::Format_RGB888);
                    pictures_[i]->setPixmap(QPixmap::fromImage(image.copy()));
                }
                status_->setText(report.ready ? QStringLiteral("Everything checks out. Replace makes the new file.")
                                              : QStringLiteral("Not possible as it is: see the rows marked FAIL."));
                report_ = report;
                progress_->setValue(100);
            });
        },
        [this] { setBusy(false); });
}

void SegmentReplacerPage::startReplace() {
    if (worker_.running() || !report_ || !report_->ready) return;
    const seg::Request r = request();
    const seg::Report report = *report_;
    setBusy(true);
    worker_.start(
        this,
        [this, r, report](const std::atomic<bool> &cancel, const Worker::Post &post) {
            const auto outcome = seg::replace(
                r, report,
                [this, post](const std::string &what, int percent) {
                    post([this, what, percent] {
                        status_->setText(qs(what));
                        progress_->setValue(percent);
                    });
                },
                &cancel);
            post([this, outcome] {
                if (!outcome) {
                    showFindings({{"Replacing", seg::Verdict::Fail, outcome.error().text}}, false);
                    status_->setText(QStringLiteral("Nothing was made."));
                    return;
                }
                showFindings(outcome->findings, false);
                if (outcome->ok) {
                    status_->setText(QStringLiteral("Done: %1").arg(qs(rtk::py::basename(outcome->output))));
                    QMessageBox::information(this, QStringLiteral("Done"),
                                             QStringLiteral("The new file was written and passed every check:\n%1")
                                                 .arg(qs(outcome->output)));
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
