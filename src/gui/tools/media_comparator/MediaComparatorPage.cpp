#include "tools/media_comparator/MediaComparatorPage.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <QComboBox>
#include <QFile>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTextEdit>
#include <QVBoxLayout>

#include "base/log.h"
#include "tools/media_comparator/media_comparator.h"

namespace cmp = rtk::media_comparator;

namespace {

QString qs(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}
std::string utf8(const QString &text) {
    return text.toUtf8().toStdString();
}

QSpinBox *spin(int low, int high, int value) {
    auto *box = new QSpinBox;
    box->setRange(low, high);
    box->setValue(value);
    return box;
}

} // namespace

MediaComparatorPage::MediaComparatorPage(const ToolContext &context, QWidget *parent)
    : ToolPage(context, parent), settings_(context.settingsFile, {{"align_idx1", std::int64_t{0}},
                                                                  {"align_idx2", std::int64_t{0}},
                                                                  {"align_offset_ms", std::int64_t{0}},
                                                                  {"align_norm_sr", std::string("48000")},
                                                                  {"align_norm_ch", std::string()},
                                                                  {"align_win_ms", std::int64_t{3000}},
                                                                  {"align_noise_db", std::int64_t{-50}},
                                                                  {"align_min_gap", std::int64_t{50}}}) {
    auto *layout = new QVBoxLayout(this);

    auto *files = new QGroupBox(QStringLiteral("Input Files"));
    auto *filesLayout = new QFormLayout(files);
    file1_ = new QLineEdit;
    file2_ = new QLineEdit;
    filesLayout->addRow(QStringLiteral("File 1 Path:"), file1_);
    filesLayout->addRow(QStringLiteral("File 2 Path:"), file2_);
    file1_->setToolTip(QStringLiteral("Full path of the first file. Its streams are the ones looked for in File 2."));
    file2_->setToolTip(QStringLiteral("Full path of the second file."));
    layout->addWidget(files);

    auto *actionRow = new QHBoxLayout;
    actionRow->addWidget(new QLabel(QStringLiteral("Action Type:")));
    action_ = new QComboBox;
    action_->addItems({QStringLiteral("Compare Streams"), QStringLiteral("Aligned Audio Comparison")});
    action_->setItemData(0,
                         QStringLiteral("Hash every stream of both files and report which streams of File 1\n"
                                        "have an identical stream in File 2, whatever order they are in."),
                         Qt::ToolTipRole);
    action_->setItemData(
        1,
        QStringLiteral("For audio that is the same but starts later in one file: measures the silence\n"
                       "at the start of each, trims the difference off, decodes and compares."),
        Qt::ToolTipRole);
    action_->setToolTip(QStringLiteral("What to do with the two files. Hover an entry in the list for what it does."));
    actionRow->addWidget(action_, 1);
    layout->addLayout(actionRow);

    options_ = new QStackedWidget;

    auto *comparePanel = new QWidget;
    auto *compareLayout = new QFormLayout(comparePanel);
    streamType_ = new QComboBox;
    streamType_->addItems(
        {QStringLiteral("All"), QStringLiteral("Video"), QStringLiteral("Audio"), QStringLiteral("Subtitle")});
    method_ = new QComboBox;
    for (const std::string_view name : cmp::methods()) method_->addItem(qs(name));
    streamType_->setToolTip(
        QStringLiteral("Which streams to hash: all of them, or only video, audio or subtitle streams."));
    method_->setItemData(0,
                         QStringLiteral("Hashes the stored packets as they are, without decoding. Fast.\n"
                                        "Matches only when the two streams are stored byte-for-byte the same."),
                         Qt::ToolTipRole);
    method_->setItemData(
        1,
        QStringLiteral("Decodes the stream and hashes the result. Slow, but matches streams that hold\n"
                       "the same picture or sound stored differently (e.g. FLAC and WAV of one recording)."),
        Qt::ToolTipRole);
    method_->setItemData(2,
                         QStringLiteral("Like Stream Copy, through ffmpeg's streamhash muxer. A second opinion\n"
                                        "when Stream Copy disagrees with what you expect."),
                         Qt::ToolTipRole);
    method_->setItemData(
        3,
        QStringLiteral("Writes the stream out in its raw format (no container) and hashes that.\n"
                       "Ignores container framing. Only for codecs with a raw format: TrueHD, AC-3, DTS, AAC,\n"
                       "FLAC, Opus, Vorbis, H.264, HEVC, MPEG-2, SRT, ASS, PCM."),
        Qt::ToolTipRole);
    method_->setToolTip(
        QStringLiteral("How each stream is hashed. Hover an entry in the list for what it does.\n"
                       "If one method says \"no match\", another may still show the content is the same."));
    compareLayout->addRow(QStringLiteral("Stream Type:"), streamType_);
    compareLayout->addRow(QStringLiteral("Hashing Method:"), method_);
    options_->addWidget(comparePanel);

    auto *alignPanel = new QWidget;
    auto *alignLayout = new QVBoxLayout(alignPanel);
    auto *r1 = new QHBoxLayout;
    r1->addWidget(new QLabel(QStringLiteral("Audio stream index (File 1):")));
    idx1_ = spin(0, 999, 0);
    r1->addWidget(idx1_);
    r1->addWidget(new QLabel(QStringLiteral("Audio stream index (File 2):")));
    idx2_ = spin(0, 999, 0);
    r1->addWidget(idx2_);
    r1->addStretch();
    auto *r2 = new QHBoxLayout;
    alignAuto_ = new QComboBox;
    alignAuto_->addItems({QStringLiteral("Auto-detect offset"), QStringLiteral("Manual offset")});
    r2->addWidget(alignAuto_);
    r2->addWidget(new QLabel(QStringLiteral("Trim from:")));
    alignApplyTo_ = new QComboBox;
    alignApplyTo_->addItems({QStringLiteral("File 1"), QStringLiteral("File 2")});
    r2->addWidget(alignApplyTo_);
    r2->addWidget(new QLabel(QStringLiteral("Align Offset (ms):")));
    offsetMs_ = spin(0, 120000, 0);
    r2->addWidget(offsetMs_);
    auto *r3 = new QFormLayout;
    normSr_ = new QLineEdit(QStringLiteral("48000"));
    normCh_ = new QLineEdit;
    normCh_->setPlaceholderText(QStringLiteral("blank=keep"));
    r3->addRow(QStringLiteral("Normalize SR (Hz):"), normSr_);
    r3->addRow(QStringLiteral("Normalize Ch:"), normCh_);
    auto *detect = new QGroupBox(QStringLiteral("Auto-Detect Settings"));
    auto *detectLayout = new QFormLayout(detect);
    winMs_ = spin(200, 20000, 3000);
    noiseDb_ = spin(-120, 0, -50);
    minGap_ = spin(0, 1000, 50);
    detectLayout->addRow(QStringLiteral("Detection window (ms):"), winMs_);
    detectLayout->addRow(QStringLiteral("Threshold (dB):"), noiseDb_);
    detectLayout->addRow(QStringLiteral("Min-gap (ms):"), minGap_);
    idx1_->setToolTip(
        QStringLiteral("The stream number (as ffprobe numbers them, from 0) of the audio stream in File 1\n"
                       "whose leading silence is measured. If it is not an audio stream, the first one is used."));
    idx2_->setToolTip(QStringLiteral("The same for File 2."));
    alignAuto_->setToolTip(
        QStringLiteral("Auto-detect: measure the silence at the start of both streams and trim the difference\n"
                       "from the file with more (when they differ by 100 ms or more).\n"
                       "Manual: trim \"Align Offset\" from the file chosen in \"Trim from\"."));
    alignApplyTo_->setToolTip(
        QStringLiteral("Manual offset: the file the offset is trimmed from. Auto-detect chooses this itself\n"
                       "when it finds a difference."));
    offsetMs_->setToolTip(QStringLiteral("Manual offset: how much to trim off the start, in milliseconds.\n"
                                         "Also used when auto-detect finds less than 100 ms of difference."));
    normSr_->setToolTip(
        QStringLiteral("Resample both to this rate before hashing, so files at different rates can match.\n"
                       "Blank means 48000. 0 keeps each stream's own rate."));
    normCh_->setToolTip(
        QStringLiteral("Downmix or upmix both to this many channels before hashing. Blank keeps each stream's own."));
    winMs_->setToolTip(QStringLiteral("Auto-detect: how much of the start of each stream is searched for silence."));
    noiseDb_->setToolTip(
        QStringLiteral("Auto-detect: anything quieter than this counts as silence. Lower (e.g. -70) is stricter."));
    minGap_->setToolTip(QStringLiteral("Auto-detect: the shortest stretch that counts as silence."));
    alignLayout->addLayout(r1);
    alignLayout->addLayout(r2);
    alignLayout->addLayout(r3);
    alignLayout->addWidget(detect);
    options_->addWidget(alignPanel);

    layout->addWidget(options_);
    connect(action_, &QComboBox::currentIndexChanged, options_, &QStackedWidget::setCurrentIndex);

    run_ = new QPushButton(QStringLiteral("Run Action"));
    connect(run_, &QPushButton::clicked, this, [this] { startAction(); });
    run_->setToolTip(QStringLiteral(
        "Run the chosen action on the two files. Nothing is written to disk; the report appears below."));
    layout->addWidget(run_);

    progress_ = new QProgressBar;
    progress_->setVisible(false);
    layout->addWidget(progress_);
    report_ = new QTextEdit;
    report_->setReadOnly(true);
    report_->setText(QStringLiteral("Awaiting action..."));
    layout->addWidget(report_, 1);

    if (const auto programs = cmp::check_programs(); !programs) {
        report_->setText(qs(programs.error().text));
        run_->setEnabled(false);
        action_->setEnabled(false);
    }

    for (const rtk::Error &problem : settings_.load()) rtk::log_error(problem);
    idx1_->setValue(static_cast<int>(settings_.whole("align_idx1")));
    idx2_->setValue(static_cast<int>(settings_.whole("align_idx2")));
    offsetMs_->setValue(static_cast<int>(settings_.whole("align_offset_ms")));
    normSr_->setText(qs(settings_.text("align_norm_sr")));
    normCh_->setText(qs(settings_.text("align_norm_ch")));
    winMs_->setValue(static_cast<int>(settings_.whole("align_win_ms")));
    noiseDb_->setValue(static_cast<int>(settings_.whole("align_noise_db")));
    minGap_->setValue(static_cast<int>(settings_.whole("align_min_gap")));
}

void MediaComparatorPage::saveSettings() {
    settings_.set("align_idx1", std::int64_t{idx1_->value()});
    settings_.set("align_idx2", std::int64_t{idx2_->value()});
    settings_.set("align_offset_ms", std::int64_t{offsetMs_->value()});
    settings_.set("align_norm_sr", utf8(normSr_->text()));
    settings_.set("align_norm_ch", utf8(normCh_->text()));
    settings_.set("align_win_ms", std::int64_t{winMs_->value()});
    settings_.set("align_noise_db", std::int64_t{noiseDb_->value()});
    settings_.set("align_min_gap", std::int64_t{minGap_->value()});
    if (auto r = settings_.save(); !r) rtk::log_error(r.error());
}

void MediaComparatorPage::shutdown() {
    worker_.stop(); // a running ffmpeg is stopped with it
}

void MediaComparatorPage::setControlsEnabled(bool enabled) {
    action_->setEnabled(enabled);
    options_->setEnabled(enabled);
    run_->setEnabled(enabled);
    file1_->setEnabled(enabled);
    file2_->setEnabled(enabled);
}

void MediaComparatorPage::startAction() {
    if (worker_.running()) return;
    setControlsEnabled(false);
    report_->setText(QStringLiteral("Starting action..."));
    const std::string file1 = QFile::encodeName(file1_->text().trimmed()).toStdString();
    const std::string file2 = QFile::encodeName(file2_->text().trimmed()).toStdString();
    const bool comparing = action_->currentIndex() == 0;
    if (file1.empty() || file2.empty()) {
        report_->setText(comparing ? QStringLiteral("Error: 'Compare Streams' requires both files.")
                                   : QStringLiteral("Error: 'Aligned Audio' requires both files."));
        setControlsEnabled(true);
        return;
    }
    progress_->setVisible(comparing);
    progress_->setValue(0);

    const auto show = [this](const std::optional<std::vector<std::string>> &report) {
        if (!report) return; // stopped
        QStringList lines;
        for (const std::string &line : *report) lines.append(qs(line));
        report_->setText(lines.join(QLatin1Char('\n')));
    };
    const auto finished = [this] {
        setControlsEnabled(true);
        progress_->setVisible(false);
    };

    if (comparing) {
        cmp::CompareParams params;
        params.file1 = file1;
        params.file2 = file2;
        params.method = utf8(method_->currentText());
        const QString type = streamType_->currentText().toLower();
        params.stream_type = type == QStringLiteral("all") ? std::string() : utf8(type);
        worker_.start(
            this,
            [this, params, show](const std::atomic<bool> &cancel, const Worker::Post &post) {
                const auto report = cmp::run_comparison(
                    params, [this, post](int percent) { post([this, percent] { progress_->setValue(percent); }); },
                    &cancel);
                post([show, report] { show(report); });
            },
            finished);
        return;
    }

    cmp::AlignParams params;
    params.file1 = file1;
    params.file2 = file2;
    params.idx1 = idx1_->value();
    params.idx2 = idx2_->value();
    params.auto_detect = alignAuto_->currentIndex() == 0;
    params.trim_file1 = alignApplyTo_->currentIndex() == 0;
    params.offset_ms = offsetMs_->value();
    // blank: 48000 for the rate, the stream's own for the channels; not a number: the same as blank
    bool ok = false;
    const int rate = normSr_->text().trimmed().toInt(&ok);
    params.sample_rate = ok ? rate : 48000;
    const int channels = normCh_->text().trimmed().toInt(&ok);
    params.channels = ok ? std::optional<int>(channels) : std::nullopt;
    params.window_ms = winMs_->value();
    params.noise_db = noiseDb_->value();
    params.min_gap_ms = minGap_->value();
    worker_.start(
        this,
        [params, show](const std::atomic<bool> &cancel, const Worker::Post &post) {
            const auto report = cmp::run_aligned_audio(params, &cancel);
            post([show, report] { show(report); });
        },
        finished);
}
