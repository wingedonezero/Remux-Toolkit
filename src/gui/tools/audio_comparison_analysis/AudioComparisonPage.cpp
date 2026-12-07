#include "tools/audio_comparison_analysis/AudioComparisonPage.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <utility>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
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
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextEdit>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "base/log.h"
#include "base/pyos.h"
#include "base/pytext.h"
#include "tools/audio_comparison_analysis/PlotView.h"

namespace audio = rtk::audio_comparison_analysis;

namespace {

constexpr int kMost = 8; // files in a run
constexpr int kPathRole = Qt::UserRole;

QString qs(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}
QString name(const std::string &path) {
    return QFile::decodeName(path.c_str());
}
std::string bytes(const QString &path) {
    return QFile::encodeName(path).toStdString();
}

// The list of files: takes files and folders dropped on it.
class SourceList : public QTreeWidget {
  public:
    std::function<void(const std::vector<std::string> &)> onPaths;

  protected:
    void dragEnterEvent(QDragEnterEvent *e) override {
        if (e->mimeData()->hasUrls()) e->acceptProposedAction();
    }
    void dragMoveEvent(QDragMoveEvent *e) override {
        if (e->mimeData()->hasUrls()) e->acceptProposedAction();
    }
    void dropEvent(QDropEvent *e) override {
        std::vector<std::string> paths;
        for (const QUrl &url : e->mimeData()->urls())
            if (url.isLocalFile()) paths.push_back(bytes(url.toLocalFile()));
        e->acceptProposedAction();
        if (onPaths && !paths.empty()) onPaths(paths);
    }
};

bool is_media(const std::string &path) {
    static const std::vector<std::string> suffixes = {".flac", ".wav", ".mka",  ".mkv", ".mp4", ".m4a",
                                                      ".aac",  ".ac3", ".eac3", ".dts", ".thd", ".ogg",
                                                      ".opus", ".mp3", ".m2ts", ".ts",  ".wv"};
    return std::find(suffixes.begin(), suffixes.end(), rtk::py::lower(rtk::py::splitext(path).second)) !=
           suffixes.end();
}

// What the table says of a result, a row each: what the row is called, what it means, and its text.
struct Row {
    const char *label, *tip;
    QString (*text)(const audio::Result &, const audio::Settings &);
};
QString fixed(double value, int decimals = 1) {
    return QString::number(value, 'f', decimals);
}
QString plus(double value, int decimals = 1) {
    return (value >= 0 ? QStringLiteral("+") : QString()) + fixed(value, decimals);
}
QString listed(const std::vector<std::string> &texts, const char *between = ", ") {
    QString out;
    for (const std::string &text : texts) out += (out.isEmpty() ? QString() : QString::fromLatin1(between)) + qs(text);
    return out;
}

const std::vector<Row> &rows() {
    using R = audio::Result;
    using S = audio::Settings;
    static const std::vector<Row> list = {
        {"Grade",
         "A (90 points and more) to F (under 60). DQ: damaged or fake, ranked under every other whatever it scores.",
         [](const R &r, const S &) { return qs(r.quality_grade); }},
        {"Score",
         "Out of 100: the part scores below by their weights (Settings tab), less the points its faults cost. Hover "
         "the cell to see them.",
         [](const R &r, const S &) { return fixed(r.score); }},
        {"Flags", "What stands out about it, in short.",
         [](const R &r, const S &s) { return listed(audio::flags(r, s)); }},
        {"Audio track", "Which of the file's tracks this is, and what it says of itself.",
         [](const R &r, const S &) {
             QString text =
                 qs(r.track) + QStringLiteral("\n%1 ch, %2 MB").arg(r.channels).arg(r.file_size_mb, 0, 'f', 1);
             if (std::fabs(r.start_s) >= 0.0005)
                 text += QStringLiteral(", starts %1 ms into its file").arg(r.start_s * 1000, 0, 'f', 0);
             return text;
         }},
        {"Volume tag",
         "AC-3 and E-AC-3 only: how loud the dialogue is said to be (dialnorm). A player that heeds it turns the track "
         "down to -31 dB, "
         "so -31 is played as it is and -23 is played 8 dB quieter. It changes nothing about the quality.",
         [](const R &r, const S &) {
             return r.dialnorm ? QStringLiteral("%1 dB").arg(*r.dialnorm) : QStringLiteral("-");
         }},
        {"Decode Integrity",
         "Whether the track decodes without errors and to its full length. A damaged track is disqualified.",
         [](const R &r, const S &) {
             if (!r.decode_damaged)
                 return r.decode_errors ? QStringLiteral("OK (%1 decoder errors, below the limit)").arg(r.decode_errors)
                                        : QStringLiteral("OK");
             QString text = QStringLiteral("DAMAGED: %1 decoder errors, %2 s missing")
                                .arg(r.decode_errors)
                                .arg(std::fabs(r.duration_mismatch_s), 0, 'f', 1);
             for (std::size_t i = 0; i < r.damaged_regions.size() && i < 3; i++)
                 text += QStringLiteral("%1%2-%3 s")
                             .arg(i ? QStringLiteral(", ") : QStringLiteral("\naround "))
                             .arg(r.damaged_regions[i].first, 0, 'f', 0)
                             .arg(r.damaged_regions[i].second, 0, 'f', 0);
             return text;
         }},
        {"Alignment",
         "How much later the sound is than the reference's (minus: earlier), and how clear that is. \"Not the same "
         "audio\": no one delay fits.",
         [](const R &r, const S &) {
             if (!r.has_reference || r.is_reference) return QStringLiteral("-");
             if (r.alignment_failed) return QStringLiteral("NOT THE SAME AUDIO");
             QString text =
                 QStringLiteral("%1 s (clarity %2)").arg(plus(r.alignment_offset_s, 3), fixed(r.alignment_confidence));
             if (r.sync_step_detected)
                 text += QStringLiteral("\nSTEP of %1 ms at %2 s")
                             .arg(plus(r.sync_step_delta_ms), fixed(r.sync_step_time_s, 0));
             return text;
         }},
        {"Mastering Score", "How near its tone is to the reference's, level and delay set aside. 100: the same.",
         [](const R &r, const S &) { return r.has_reference ? fixed(r.mastering_score) : QStringLiteral("-"); }},
        {"EQ Delta",
         "Against the reference, over the whole track: the clarity of speech (2 to 7 kHz; a minus is muffled) and the "
         "bass around 120 Hz (a plus is boomy).",
         [](const R &r, const S &) {
             if (!r.has_reference || r.is_reference) return QStringLiteral("-");
             return QStringLiteral("2-7 kHz %1 dB, 120 Hz %2 dB").arg(plus(r.eq_muffle_db), plus(r.eq_boom_db)) +
                    (r.eq_warnings.empty() ? QString() : QStringLiteral("\n") + listed(r.eq_warnings));
         }},
        {"Cutoff",
         "The highest pitch the track has anything at. A step down near 16 kHz and the like is the mark of a lossy "
         "encode.",
         [](const R &r, const S &) {
             return QStringLiteral("%1 kHz%2")
                 .arg(fixed(r.freq_cutoff_hz / 1000), r.shelf_detected ? QStringLiteral(" (shelf)") : QString());
         }},
        {"Crest Factor",
         "The peak over the loudest fifth of the track, as a DR meter has it. 16 dB and more is dynamic; under 8 is "
         "squashed flat.",
         [](const R &r, const S &) { return QStringLiteral("%1 dB").arg(fixed(r.dr_db)); }},
        {"Loudness",
         "The mean level of the track, and how much louder or quieter it is than the middle one of the list.",
         [](const R &r, const S &) {
             return QStringLiteral("%1 dB (%2)").arg(fixed(r.loudness_db), plus(r.loudness_offset_db));
         }},
        {"Loudness Range", "How far apart its quiet and its loud passages are.",
         [](const R &r, const S &) { return QStringLiteral("%1 dB").arg(fixed(r.loudness_range_db)); }},
        {"True Peak", "The highest level between the samples. Over 0 dB a player may clip.",
         [](const R &r, const S &) { return QStringLiteral("%1 dBFS").arg(fixed(r.true_peak_db, 2)); }},
        {"Dialog Balance", "The body of speech over its clarity. Well over 6 dB: dialog-heavy or dull; a minus: thin.",
         [](const R &r, const S &) { return QStringLiteral("%1 dB").arg(fixed(r.dialog_balance_db)); }},
        {"Channel Integrity",
         "Multichannel tracks: whether the channels are really separate, the LFE is alive and nothing is swapped.",
         [](const R &r, const S &) {
             QString text = r.fake_multichannel ? QStringLiteral("FAKE MULTICHANNEL: ") : QString();
             text += listed(r.fake_reasons, "; ");
             if (r.surround_swap_detected)
                 text += (text.isEmpty() ? QString() : QStringLiteral(", ")) + QStringLiteral("Surround swap");
             if (r.lfe_rolloff_error)
                 text += (text.isEmpty() ? QString() : QStringLiteral(", ")) + QStringLiteral("LFE roll-off");
             return text.isEmpty() ? QStringLiteral("OK") : text;
         }},
        {"Pitch/Speed", "Its pitch over the reference's. 1.0417 is a film sped up for PAL.",
         [](const R &r, const S &) {
             return r.pitch_ratio ? QStringLiteral("%1x").arg(fixed(*r.pitch_ratio, 4)) : QStringLiteral("-");
         }},
        {"Pops/Crackles",
         "Where the level jumps from one sample to the next. Loud effects make such jumps too: a list alike in every "
         "file is the film's own.",
         [](const R &r, const S &) {
             QString text;
             for (std::size_t i = 0; i < r.glitch_timestamps.size() && i < 6; i++)
                 text +=
                     (i ? QStringLiteral(", ") : QString()) + fixed(r.glitch_timestamps[i], 2) + QStringLiteral(" s");
             return r.glitch_timestamps.empty()      ? QStringLiteral("None")
                    : r.glitch_timestamps.size() > 6 ? text + QStringLiteral(", ...")
                                                     : text;
         }},
        {"Limiting Hot Spots", "Stretches held at the limit: the sound was squashed against full scale there.",
         [](const R &r, const S &) {
             QString text;
             for (std::size_t i = 0; i < r.limiting_segments.size() && i < 3; i++)
                 text += (i ? QStringLiteral(", ") : QString()) + fixed(r.limiting_segments[i].first) +
                         QStringLiteral(" s");
             return r.limiting_segments.empty()
                        ? QStringLiteral("None")
                        : QStringLiteral("%1 (%2%3)")
                              .arg(r.limiting_segments.size())
                              .arg(text, r.limiting_segments.size() > 3 ? QStringLiteral(", ...") : QString());
         }},
        {"Part Scores",
         "Of 100 each: frequency range, dynamics, cleanliness, dialogue, format, efficiency (the smaller file has "
         "more).",
         [](const R &r, const S &) {
             return QStringLiteral("Freq %1 | Dyn %2 | Clean %3\nDialog %4 | Fmt %5 | Eff %6")
                 .arg(fixed(r.freq_score), fixed(r.dr_score), fixed(r.cleanliness_score), fixed(r.dialogue_score),
                      fixed(r.format_score), fixed(r.efficiency_score));
         }},
    };
    return list;
}

std::vector<rtk::SettingDefault> defaults() {
    std::vector<rtk::SettingDefault> out = {{"language", std::string()}};
    const audio::Settings meant;
    for (const audio::SettingInfo &info : audio::settings_info()) {
        if (info.whole)
            out.push_back({std::string(info.key), static_cast<std::int64_t>(info.get(meant))});
        else
            out.push_back({std::string(info.key), info.get(meant)});
    }
    return out;
}

} // namespace

AudioComparisonPage::AudioComparisonPage(const ToolContext &context, QWidget *parent)
    : ToolPage(context, parent), settings_(context.settingsFile, defaults()) {
    auto *layout = new QVBoxLayout(this);
    auto *tabs = new QTabWidget;
    layout->addWidget(tabs);

    auto *analysis = new QWidget;
    auto *column = new QVBoxLayout(analysis);
    auto *split = new QSplitter(Qt::Vertical);
    sourcesBox_ = makeSources();
    split->addWidget(sourcesBox_);

    auto *lower = new QWidget;
    auto *lowerLayout = new QVBoxLayout(lower);
    lowerLayout->setContentsMargins(0, 0, 0, 0);
    auto *actions = new QHBoxLayout;
    const auto button = [&](QHBoxLayout *row, const QString &text, const QString &tip, std::function<void()> action) {
        auto *made = new QPushButton(text);
        made->setToolTip(tip);
        connect(made, &QPushButton::clicked, this, [action = std::move(action)] { action(); });
        row->addWidget(made);
        return made;
    };
    run_ = button(
        actions, QStringLiteral("Run Analysis"),
        QStringLiteral(
            "Decodes and measures the track chosen of every file, scores them and ranks them. The files are only "
            "read.\n"
            "About 10 seconds for a 24-minute stereo track; the decoded sound is in the app's temp folder meanwhile."),
        [this] { run(); });
    stop_ =
        button(actions, QStringLiteral("Stop"), QStringLiteral("Stops the analysis; nothing is kept of it."), [this] {
            worker_.cancel();
            stop_->setEnabled(false);
            status_->setText(QStringLiteral("Stopping..."));
        });
    button(actions, QStringLiteral("Clear"),
           QStringLiteral("Empties the list of files and the results. Nothing on disk changes."),
           [this] { clearAll(); });
    export_ = button(
        actions, QStringLiteral("Export Results"),
        QStringLiteral("Saves everything that was measured, and the settings it was measured with, as a JSON file."),
        [this] { exportResults(); });
    status_ = new QLabel(QStringLiteral("Add files, choose the audio track of each, then Run Analysis."));
    actions->addSpacing(12);
    actions->addWidget(status_, 1);
    progress_ = new QProgressBar;
    progress_->setRange(0, 1000);
    progress_->setValue(0);
    progress_->setFixedWidth(220);
    actions->addWidget(progress_);
    lowerLayout->addLayout(actions);
    auto *views = new QTabWidget;
    views->addTab(makeResults(), QStringLiteral("Results"));
    views->addTab(makeSpectrograms(), QStringLiteral("Spectrograms"));
    views->addTab(makeForensic(), QStringLiteral("Forensic"));
    views->addTab(makeLog(), QStringLiteral("Log"));
    lowerLayout->addWidget(views, 1);
    split->addWidget(lower);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setSizes({210, 560});
    column->addWidget(split);
    tabs->addTab(analysis, QStringLiteral("Analysis"));
    settingsPanel_ = makeSettings();
    tabs->addTab(settingsPanel_, QStringLiteral("Settings"));

    for (const rtk::Error &problem : settings_.load()) rtk::log_error(problem);
    language_->setEditText(qs(settings_.text("language")));
    for (const audio::SettingInfo &info : audio::settings_info())
        boxes_.at(std::string(info.key))
            ->setValue(info.whole ? static_cast<double>(settings_.whole(info.key)) : settings_.number(info.key));
    refreshSources();
    showResults();
    setBusy(false);
}

QWidget *AudioComparisonPage::makeSources() {
    auto *box = new QGroupBox(QStringLiteral("Sources  (drag files or folders here, up to %1 in a run)").arg(kMost));
    auto *layout = new QVBoxLayout(box);
    auto *list = new SourceList;
    sources_ = list;
    list->onPaths = [this](const std::vector<std::string> &paths) { addPaths(paths); };
    list->setAcceptDrops(true);
    list->setRootIsDecorated(false);
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list->setHeaderLabels({QStringLiteral("File"), QStringLiteral("Audio track")});
    list->header()->setStretchLastSection(false);
    list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    list->setColumnWidth(1, 380);
    list->setMinimumHeight(90);
    list->setToolTip(QStringLiteral(
        "The files to compare, and which audio track of each is taken. The one marked with a star is the reference\n"
        "(the first one added, until you choose another).\n"
        "Double-click a file to make it the reference. Adding a file again adds its next audio track."));
    connect(list, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item) { setReference(item); });
    layout->addWidget(list, 1);

    auto *row = new QHBoxLayout;
    const auto button = [&](const QString &text, const QString &tip, std::function<void()> action) {
        auto *made = new QPushButton(text);
        made->setToolTip(tip);
        connect(made, &QPushButton::clicked, this, [action = std::move(action)] { action(); });
        row->addWidget(made);
    };
    button(QStringLiteral("Add Files..."), QStringLiteral("Choose audio or video files to add to the list."), [this] {
        const QStringList chosen = QFileDialog::getOpenFileNames(
            this, QStringLiteral("Select Audio Files"), QDir::homePath(),
            QStringLiteral("Audio/Video Files (*.flac *.wav *.mka *.mkv *.mp4 *.m4a *.aac *.ac3 *.eac3 *.dts *.thd "
                           "*.ogg *.opus *.mp3 *.m2ts *.ts *.wv);;All (*)"));
        std::vector<std::string> paths;
        for (const QString &path : chosen) paths.push_back(bytes(path));
        addPaths(paths);
    });
    button(QStringLiteral("Add Folder..."),
           QStringLiteral("Adds every audio and video file of a folder and its sub-folders."), [this] {
               const QString chosen =
                   QFileDialog::getExistingDirectory(this, QStringLiteral("Select Folder"), QDir::homePath());
               if (!chosen.isEmpty()) addPaths({bytes(chosen)});
           });
    button(QStringLiteral("Remove Selected"), QStringLiteral("Takes the selected files off the list."), [this] {
        for (QTreeWidgetItem *item : sources_->selectedItems()) {
            if (item == reference_) reference_ = nullptr;
            delete item;
        }
        refreshSources();
    });
    button(
        QStringLiteral("Set as Reference"),
        QStringLiteral(
            "What every other file is held against: the delay, the difference in tone, whether it is the same audio.\n"
            "Take the copy you trust most. Double-clicking a file does the same."),
        [this] {
            if (const auto chosen = sources_->selectedItems(); !chosen.isEmpty())
                setReference(chosen.front());
            else
                status_->setText(QStringLiteral("Select a file first, then Set as Reference."));
        });
    button(QStringLiteral("Clear Reference"), QStringLiteral("No reference: every file is measured for itself only."),
           [this] { setReference(nullptr); });
    row->addSpacing(12);
    row->addWidget(new QLabel(QStringLiteral("Language:")));
    language_ = new QComboBox;
    language_->setEditable(true);
    language_->setInsertPolicy(QComboBox::NoInsert);
    language_->setFixedWidth(90);
    language_->setToolTip(QStringLiteral(
        "Takes the first audio track of this language (eng, jpn) of every file, those on the list and those added "
        "later.\n"
        "Empty: each file's first audio track. The track of a single file can still be changed in the list."));
    connect(language_, &QComboBox::currentTextChanged, this, [this](const QString &text) { useLanguage(text); });
    row->addWidget(language_);
    row->addStretch(1);
    layout->addLayout(row);
    return box;
}

QWidget *AudioComparisonPage::makeResults() {
    auto *panel = new QWidget;
    auto *layout = new QVBoxLayout(panel);
    same_ = new QLabel;
    same_->setWordWrap(true);
    same_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    same_->setStyleSheet(
        QStringLiteral("background:#1e7d34; color:white; padding:8px; border-radius:4px; font-weight:bold;"));
    layout->addWidget(same_);
    auto *split = new QSplitter(Qt::Vertical);
    table_ = new QTableWidget;
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setWordWrap(true);
    table_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table_->horizontalHeader()->setTextElideMode(Qt::ElideMiddle); // a long name keeps its start and its end
    table_->setToolTip(
        QStringLiteral("The files side by side, best first. Hover the name of a row to see what it means."));
    split->addWidget(table_);
    verdict_ = new QTextEdit;
    verdict_->setReadOnly(true);
    verdict_->setPlaceholderText(QStringLiteral("The verdict, and a line about each file, will be here."));
    verdict_->setToolTip(QStringLiteral("The best copy and why, then every file in the order it was ranked."));
    split->addWidget(verdict_);
    split->setSizes({400, 130});
    layout->addWidget(split, 1);
    return panel;
}

QWidget *AudioComparisonPage::makeSpectrograms() {
    auto *panel = new QWidget;
    auto *layout = new QVBoxLayout(panel);
    auto *row = new QHBoxLayout;
    compare_ = new QCheckBox(QStringLiteral("Compare two side by side"));
    compare_->setToolTip(QStringLiteral("Shows a second file's spectrogram beside the first."));
    connect(compare_, &QCheckBox::toggled, this, [this] { showSpectrograms(); });
    row->addWidget(compare_);
    row->addSpacing(12);
    const auto picker = [&](const QString &tip) {
        auto *made = new QComboBox;
        made->setToolTip(tip);
        made->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        connect(made, &QComboBox::currentIndexChanged, this, [this] { showSpectrograms(); });
        row->addWidget(made, 1);
        return made;
    };
    row->addWidget(new QLabel(QStringLiteral("Left:")));
    left_ = picker(QStringLiteral("The file shown (on the left)."));
    rightLabel_ = new QLabel(QStringLiteral("Right:"));
    row->addWidget(rightLabel_);
    right_ = picker(QStringLiteral("The file shown on the right."));
    layout->addLayout(row);
    auto *split = new QSplitter(Qt::Horizontal);
    const QString tip = QStringLiteral("Time from left to right, pitch from bottom to top, the brighter the louder. A "
                                       "lossy encode often has nothing above a straight line "
                                       "(16 kHz and the like).\nClick to open it in a window of its own.");
    leftView_ = new PlotView;
    leftView_->setToolTip(tip);
    rightView_ = new PlotView;
    rightView_->setToolTip(tip);
    split->addWidget(leftView_);
    split->addWidget(rightView_);
    layout->addWidget(split, 1);
    return panel;
}

QWidget *AudioComparisonPage::makeForensic() {
    auto *panel = new QWidget;
    auto *layout = new QVBoxLayout(panel);
    auto *row = new QHBoxLayout;
    row->addWidget(new QLabel(QStringLiteral("File:")));
    forensicFile_ = new QComboBox;
    forensicFile_->setToolTip(QStringLiteral("The file the pictures below are of."));
    forensicFile_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    connect(forensicFile_, &QComboBox::currentIndexChanged, this, [this] { showForensic(); });
    row->addWidget(forensicFile_, 1);
    layout->addLayout(row);
    forensicNote_ = new QLabel;
    forensicNote_->setWordWrap(true);
    layout->addWidget(forensicNote_);
    auto *tabs = new QTabWidget;
    const auto view = [&](const QString &title, const QString &tip) {
        auto *made = new PlotView;
        made->setToolTip(tip + QStringLiteral("\nClick to open it in a window of its own."));
        tabs->addTab(made, title);
        return made;
    };
    difference_ = view(QStringLiteral("Difference Spectrum"),
                       QStringLiteral("How much more (up) or less (down) the file has of each pitch than the "
                                      "reference, level and delay set aside.\nA flat line at 0: the same tone."));
    delta_ = view(QStringLiteral("EQ Delta Over Time"),
                  QStringLiteral("The same over time: red where the file has more than the reference, blue where it "
                                 "has less. Grey all over: the same.\n"
                                 "A red or blue patch at one time only is something added or taken out there."));
    clipping_ = view(QStringLiteral("Clipping Heatmap"), QStringLiteral("The share of clipped samples, over time."));
    limiting_ =
        view(QStringLiteral("Limiting Heatmap"), QStringLiteral("How hard the sound is held at the limit, over time."));
    auto *waves = new QWidget;
    auto *wavesLayout = new QVBoxLayout(waves);
    wavesLayout->setContentsMargins(0, 0, 0, 0);
    zoom_ = new QComboBox;
    zoom_->setToolTip(QStringLiteral("Which of the stretches held at the limit is shown."));
    connect(zoom_, &QComboBox::currentIndexChanged, this, [this] {
        const int file = forensicFile_->currentIndex(), at = zoom_->currentIndex();
        if (file < 0 || at < 0 || static_cast<std::size_t>(file) >= results_.size()) return;
        const auto &waves_of = results_[static_cast<std::size_t>(file)].plots.limited;
        if (static_cast<std::size_t>(at) >= waves_of.size()) return;
        const auto &wave = waves_of[static_cast<std::size_t>(at)];
        auto plot = std::make_shared<Plot>();
        plot->kind = Plot::Kind::Wave;
        plot->title = QStringLiteral("Waveform, %1 to %2 s").arg(wave.start_s, 0, 'f', 2).arg(wave.end_s, 0, 'f', 2);
        plot->yLabel = QStringLiteral("Level (1 is full scale)");
        plot->values = wave.samples;
        plot->start = wave.start_s;
        plot->end = wave.end_s;
        wave_->show(plot);
    });
    wavesLayout->addWidget(zoom_);
    wave_ = new PlotView;
    wave_->setToolTip(QStringLiteral("A stretch that is held at the limit, close up: flat tops are squashed "
                                     "peaks.\nClick to open it in a window of its own."));
    wavesLayout->addWidget(wave_, 1);
    tabs->addTab(waves, QStringLiteral("Limiting Waveform"));
    layout->addWidget(tabs, 1);
    return panel;
}

QWidget *AudioComparisonPage::makeLog() {
    log_ = new QTextEdit;
    log_->setReadOnly(true);
    log_->setPlaceholderText(QStringLiteral("What was done will be listed here."));
    log_->setToolTip(QStringLiteral("What was done, step by step."));
    return log_;
}

QWidget *AudioComparisonPage::makeSettings() {
    auto *panel = new QWidget;
    auto *layout = new QVBoxLayout(panel);
    auto *row = new QHBoxLayout;
    auto *note =
        new QLabel(QStringLiteral("These are set to what the tool was made with. Hover one to see what it does."));
    row->addWidget(note, 1);
    auto *reset = new QPushButton(QStringLiteral("Reset to Defaults"));
    reset->setToolTip(QStringLiteral("Puts every setting below back to what it was at first."));
    connect(reset, &QPushButton::clicked, this, [this] {
        const audio::Settings meant;
        for (const audio::SettingInfo &info : audio::settings_info())
            boxes_.at(std::string(info.key))->setValue(info.get(meant));
    });
    row->addWidget(reset);
    layout->addLayout(row);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto *content = new QWidget;
    auto *columns = new QHBoxLayout(content);
    auto *first = new QVBoxLayout, *second = new QVBoxLayout;
    columns->addLayout(first, 1);
    columns->addLayout(second, 1);
    std::map<std::string_view, QFormLayout *> groups;
    int made = 0;
    for (const audio::SettingInfo &info : audio::settings_info()) {
        if (!groups.contains(info.group)) {
            auto *box = new QGroupBox(qs(info.group));
            groups[info.group] = new QFormLayout(box);
            (made++ < 4 ? first : second)->addWidget(box);
        }
        auto *spin = new QDoubleSpinBox;
        spin->setDecimals(info.decimals);
        spin->setRange(info.low, info.high);
        spin->setSingleStep(info.step);
        spin->setToolTip(qs(info.tip));
        auto *label = new QLabel(qs(info.label));
        label->setToolTip(qs(info.tip));
        groups[info.group]->addRow(label, spin);
        boxes_[std::string(info.key)] = spin;
    }
    first->addStretch(1);
    second->addStretch(1);
    scroll->setWidget(content);
    layout->addWidget(scroll, 1);
    return panel;
}

// ---- the files ----

void AudioComparisonPage::addPaths(const std::vector<std::string> &paths) {
    if (paths.empty()) return;
    QApplication::setOverrideCursor(Qt::WaitCursor); // each file's tracks are read
    int added = 0;
    for (const std::string &path : paths) {
        std::error_code problem;
        if (!std::filesystem::is_directory(path, problem)) {
            added += addFile(path);
            continue;
        }
        std::vector<std::string> found;
        for (auto it = std::filesystem::recursive_directory_iterator(
                 path, std::filesystem::directory_options::skip_permission_denied, problem);
             !problem && it != std::filesystem::recursive_directory_iterator(); it.increment(problem)) {
            std::error_code ignored;
            if (it->is_regular_file(ignored) && is_media(it->path().string())) found.push_back(it->path().string());
        }
        std::sort(found.begin(), found.end());
        for (const std::string &file : found) added += addFile(file);
    }
    QApplication::restoreOverrideCursor();
    refreshSources();
    const int count = sources_->topLevelItemCount();
    status_->setText(
        added == 0      ? QStringLiteral("Nothing added: no audio in it, or every track of it is on the list already.")
        : count > kMost ? QStringLiteral("%1 files listed; only the first %2 will be analysed.").arg(count).arg(kMost)
                        : QStringLiteral("Added %1 file(s); %2 listed.").arg(added).arg(count));
}

bool AudioComparisonPage::addFile(const std::string &path) {
    const std::vector<audio::Track> tracks = audio::audio_tracks(path);
    if (tracks.empty()) return false;
    // which of its tracks are on the list already
    std::vector<int> taken;
    for (int i = 0; i < sources_->topLevelItemCount(); i++)
        if (const audio::Source source = sourceOf(sources_->topLevelItem(i)); source.path == path)
            taken.push_back(source.stream);
    if (taken.size() >= tracks.size()) return false;

    auto *item = new QTreeWidgetItem(sources_);
    item->setData(0, kPathRole, QByteArray(path.data(), static_cast<qsizetype>(path.size())));
    item->setToolTip(0, name(path));
    auto *choice = new QComboBox;
    choice->setToolTip(QStringLiteral("Which audio track of this file is taken."));
    int wanted = -1;
    for (const audio::Track &track : tracks) {
        choice->addItem(qs(track.label()), track.index);
        choice->setItemData(choice->count() - 1, qs(track.language), Qt::UserRole + 1);
        const bool is_free = std::find(taken.begin(), taken.end(), track.index) == taken.end();
        const bool is_spoken =
            !taken.empty() || language_->currentText().isEmpty() || qs(track.language) == language_->currentText();
        if (wanted < 0 && is_free && is_spoken) wanted = choice->count() - 1;
        if (!track.language.empty() && language_->findText(qs(track.language)) < 0) {
            const QSignalBlocker quiet(language_);
            const QString typed = language_->currentText();
            if (language_->count() == 0) language_->addItem(QString());
            language_->addItem(qs(track.language));
            language_->setEditText(typed);
        }
    }
    choice->setCurrentIndex(std::max(wanted, 0));
    sources_->setItemWidget(item, 1, choice);
    // the first of the list is the reference until another is chosen
    if (sources_->topLevelItemCount() == 1) reference_ = item;
    return true;
}

void AudioComparisonPage::useLanguage(const QString &language) {
    for (int i = 0; i < sources_->topLevelItemCount(); i++) {
        auto *choice = static_cast<QComboBox *>(sources_->itemWidget(sources_->topLevelItem(i), 1));
        if (!choice) continue;
        if (language.isEmpty()) {
            choice->setCurrentIndex(0);
            continue;
        }
        for (int t = 0; t < choice->count(); t++)
            if (choice->itemData(t, Qt::UserRole + 1).toString() == language) {
                choice->setCurrentIndex(t);
                break;
            }
    }
}

audio::Source AudioComparisonPage::sourceOf(QTreeWidgetItem *item) const {
    const auto *choice = static_cast<QComboBox *>(sources_->itemWidget(item, 1));
    return {item->data(0, kPathRole).toByteArray().toStdString(), choice ? choice->currentData().toInt() : -1};
}

void AudioComparisonPage::setReference(QTreeWidgetItem *item) {
    reference_ = item;
    refreshSources();
}

void AudioComparisonPage::refreshSources() {
    std::vector<audio::Source> all;
    for (int i = 0; i < sources_->topLevelItemCount(); i++) all.push_back(sourceOf(sources_->topLevelItem(i)));
    const std::vector<std::string> names = audio::short_names(all);
    for (int i = 0; i < sources_->topLevelItemCount(); i++) {
        QTreeWidgetItem *item = sources_->topLevelItem(i);
        const bool is_ref = item == reference_;
        item->setText(0, (is_ref ? QStringLiteral("★ REFERENCE - ") : QString()) +
                             name(names[static_cast<std::size_t>(i)]) +
                             (i >= kMost ? QStringLiteral("  (not analysed: over the limit)") : QString()));
        QFont font = item->font(0);
        font.setBold(is_ref);
        item->setFont(0, font);
    }
}

void AudioComparisonPage::clearAll() {
    if (worker_.running()) return;
    reference_ = nullptr;
    sources_->clear();
    results_.clear();
    log_->clear();
    progress_->setValue(0);
    showResults();
    setBusy(false);
    status_->setText(QStringLiteral("Add files, choose the audio track of each, then Run Analysis."));
}

// ---- a run ----

audio::Settings AudioComparisonPage::gatherSettings() const {
    audio::Settings s;
    for (const audio::SettingInfo &info : audio::settings_info())
        info.set(s, boxes_.at(std::string(info.key))->value());
    return s;
}

void AudioComparisonPage::saveSettings() {
    settings_.set("language", language_->currentText().toUtf8().toStdString());
    for (const audio::SettingInfo &info : audio::settings_info()) {
        const double value = boxes_.at(std::string(info.key))->value();
        if (info.whole)
            settings_.set(info.key, static_cast<std::int64_t>(value));
        else
            settings_.set(info.key, value);
    }
    if (auto r = settings_.save(); !r) rtk::log_error(r.error());
}

void AudioComparisonPage::shutdown() {
    worker_.stop();
}

void AudioComparisonPage::setBusy(bool busy) {
    run_->setEnabled(!busy);
    stop_->setEnabled(busy);
    export_->setEnabled(!busy && !results_.empty());
    sourcesBox_->setEnabled(!busy);
    settingsPanel_->setEnabled(!busy);
}

void AudioComparisonPage::run() {
    if (worker_.running()) return;
    std::vector<audio::Source> files;
    std::optional<std::size_t> reference;
    for (int i = 0; i < sources_->topLevelItemCount() && i < kMost; i++) {
        if (sources_->topLevelItem(i) == reference_) reference = static_cast<std::size_t>(i);
        files.push_back(sourceOf(sources_->topLevelItem(i)));
    }
    if (files.empty()) {
        QMessageBox::warning(this, QStringLiteral("No files"),
                             QStringLiteral("Add at least one audio file to analyse."));
        return;
    }
    used_ = gatherSettings();
    results_.clear();
    showResults();
    log_->append(QStringLiteral("Starting analysis of %1 file(s)...").arg(files.size()));
    progress_->setValue(0);
    setBusy(true);
    worker_.start(
        this,
        [this, files, reference, s = used_, temp = context().tempFolder](const std::atomic<bool> &cancel,
                                                                         const Worker::Post &post) {
            audio::Events events;
            events.progress = [&](double fraction) {
                post([this, fraction] { progress_->setValue(static_cast<int>(fraction * 1000)); });
            };
            events.status = [&](const std::string &text) {
                post([this, text] {
                    status_->setText(qs(text));
                    log_->append(qs(text));
                });
            };
            auto found = audio::analyze(files, reference, s, temp, events, &cancel);
            if (!found) {
                post([this, text = found.error().text] {
                    progress_->setValue(0);
                    status_->setText(qs(text));
                    log_->append(qs(text));
                    if (text != "Stopped.")
                        QMessageBox::critical(this, QStringLiteral("The analysis failed"), qs(text));
                });
                return;
            }
            auto kept = std::make_shared<std::vector<audio::Result>>(std::move(*found));
            post([this, kept, with_ref = reference.has_value()] {
                results_ = std::move(*kept);
                const auto out = std::count_if(results_.begin(), results_.end(),
                                               [](const audio::Result &r) { return r.disqualified; });
                progress_->setValue(1000);
                log_->append(QStringLiteral("Analysis complete."));
                status_->setText(
                    QStringLiteral("Done: %1 file(s) analysed, %2 disqualified.").arg(results_.size()).arg(out) +
                    (with_ref ? QString()
                              : QStringLiteral("  No reference was set, so they were not held against one another.")));
                showResults();
            });
        },
        [this] { setBusy(false); });
}

// ---- what was found ----

void AudioComparisonPage::showResults() {
    const QString same = qs(audio::same_sound_text(results_));
    same_->setText(same);
    same_->setVisible(!same.isEmpty());

    table_->clear();
    table_->setRowCount(static_cast<int>(rows().size()));
    table_->setColumnCount(static_cast<int>(results_.size()));
    for (std::size_t i = 0; i < rows().size(); i++) {
        auto *header = new QTableWidgetItem(QString::fromLatin1(rows()[i].label));
        header->setToolTip(QString::fromLatin1(rows()[i].tip));
        table_->setVerticalHeaderItem(static_cast<int>(i), header);
    }
    for (std::size_t c = 0; c < results_.size(); c++) {
        const audio::Result &r = results_[c];
        auto *header =
            new QTableWidgetItem(QStringLiteral("#%1  %2%3")
                                     .arg(c + 1)
                                     .arg(r.is_reference ? QStringLiteral("[reference]  ") : QString(), name(r.name)));
        header->setToolTip(name(r.path));
        table_->setHorizontalHeaderItem(static_cast<int>(c), header);
        for (std::size_t i = 0; i < rows().size(); i++) {
            auto *cell = new QTableWidgetItem(rows()[i].text(r, used_));
            cell->setToolTip(QString::fromLatin1(rows()[i].tip));
            if (i < 2) {
                QFont font = cell->font();
                font.setBold(true);
                font.setPointSizeF(font.pointSizeF() * 1.25);
                cell->setFont(font);
            }
            if (i == 1) {
                QString text = QStringLiteral("%1 points by the parts' weights").arg(r.base_score, 0, 'f', 1);
                for (const auto &[what, points] : r.penalties)
                    text += QStringLiteral("\n- %1  %2")
                                .arg(points, 0, 'f', 1)
                                .arg(qs(what).replace(QLatin1Char('_'), QLatin1Char(' ')));
                cell->setToolTip(text);
            }
            table_->setItem(static_cast<int>(i), static_cast<int>(c), cell);
        }
    }
    table_->horizontalHeader()->setSectionResizeMode(results_.size() <= 4 ? QHeaderView::Stretch
                                                                          : QHeaderView::Interactive);
    if (results_.size() > 4) table_->horizontalHeader()->setDefaultSectionSize(300);
    table_->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);

    QString text = qs(audio::verdict_text(results_));
    for (std::size_t i = 0; i < results_.size(); i++)
        text += QStringLiteral("%1Ranked #%2: %3%4 - %5 (Score %6)")
                    .arg(i == 0 ? QStringLiteral("\n\n") : QStringLiteral("\n"))
                    .arg(i + 1)
                    .arg(results_[i].disqualified ? QStringLiteral("[DQ] ") : QString(), name(results_[i].name),
                         qs(results_[i].summary), fixed(results_[i].score));
    verdict_->setPlainText(text);

    for (QComboBox *picker : {left_, right_, forensicFile_}) {
        const QSignalBlocker quiet(picker);
        picker->clear();
        for (const audio::Result &r : results_)
            picker->addItem(
                QStringLiteral("%1  (%2)%3")
                    .arg(name(r.name), qs(r.track), r.is_reference ? QStringLiteral("  [reference]") : QString()));
    }
    if (results_.size() > 1) {
        const QSignalBlocker quiet(right_);
        right_->setCurrentIndex(1);
    }
    // the first there is a difference to see of, or else the first that is not the reference
    int shown = -1;
    for (std::size_t i = 0; i < results_.size(); i++)
        if (!results_[i].is_reference && (shown < 0 || (!results_[static_cast<std::size_t>(shown)].same_sound.empty() &&
                                                        results_[i].same_sound.empty())))
            shown = static_cast<int>(i);
    if (shown >= 0) {
        const QSignalBlocker quiet(forensicFile_);
        forensicFile_->setCurrentIndex(shown);
    }
    showSpectrograms();
    showForensic();
}

void AudioComparisonPage::showSpectrograms() {
    const bool two = compare_->isChecked();
    for (QWidget *w : std::initializer_list<QWidget *>{right_, rightLabel_, rightView_}) w->setVisible(two);
    const auto show = [&](PlotView *view, const QComboBox *picker) {
        const int at = picker->currentIndex();
        if (at < 0 || static_cast<std::size_t>(at) >= results_.size())
            return view->show(nullptr, QStringLiteral("Run an analysis to see spectrograms."));
        const audio::Result &r = results_[static_cast<std::size_t>(at)];
        auto plot = std::make_shared<Plot>();
        plot->kind = Plot::Kind::Mel;
        plot->title = name(r.name) + QStringLiteral("  (") + qs(r.track) + QStringLiteral(")");
        plot->map = r.plots.mel_db;
        plot->end = r.duration_s;
        plot->top = r.sample_rate / 2.0;
        view->show(plot);
    };
    show(leftView_, left_);
    if (two) show(rightView_, right_);
}

void AudioComparisonPage::showForensic() {
    const int at = forensicFile_->currentIndex();
    const bool any = at >= 0 && static_cast<std::size_t>(at) < results_.size();
    forensicNote_->setVisible(any);
    {
        const QSignalBlocker quiet(zoom_);
        zoom_->clear();
    }
    zoom_->setEnabled(false);
    if (!any) {
        for (PlotView *view : {difference_, delta_, clipping_, limiting_, wave_})
            view->show(nullptr, QStringLiteral("Run an analysis first."));
        return;
    }
    const audio::Result &r = results_[static_cast<std::size_t>(at)];
    const QString why =
        r.is_reference
            ? QStringLiteral("This file is the reference, so it is not held against itself. Pick one of the others.")
        : !r.has_reference ? QStringLiteral("No reference was set, so there is nothing to hold it against. Select a "
                                            "file, press \"Set as Reference\" and run again.")
                           : QString();
    forensicNote_->setText(
        !why.isEmpty() ? why
        : !r.same_sound.empty()
            ? QStringLiteral(
                  "This is the same audio as the reference, sample for sample: there is no difference to see.")
        : r.alignment_failed ? QStringLiteral("This is not the same audio as the reference. What follows compares "
                                              "their tone as a whole, not moment by moment.")
                             : QString());
    forensicNote_->setVisible(!forensicNote_->text().isEmpty());

    const auto plot = [&](Plot::Kind kind, const QString &title, const QString &side) {
        auto made = std::make_shared<Plot>();
        made->kind = kind;
        made->title = title;
        made->yLabel = side;
        return made;
    };
    if (r.plots.difference_db.empty()) {
        difference_->show(nullptr, why);
    } else {
        auto p = plot(Plot::Kind::Spectrum, QStringLiteral("Difference Spectrum (file minus reference)"),
                      QStringLiteral("dB"));
        p->values = r.plots.difference_db;
        p->end = r.sample_rate / 2.0;
        difference_->show(p);
    }
    if (r.plots.delta_db.values.empty()) {
        delta_->show(nullptr, why.isEmpty() ? QStringLiteral("Could not be made for this pair.") : why);
    } else {
        auto p = plot(Plot::Kind::Delta, QStringLiteral("EQ Delta Over Time (file minus reference)"), QString());
        p->map = r.plots.delta_db;
        p->end = r.alignment_failed ? r.duration_s : r.aligned_duration_s;
        p->top = r.sample_rate / 2.0;
        delta_->show(p);
    }
    const auto bars = [&](PlotView *view, const std::vector<float> &values, double block, const QString &title,
                          const QString &side, const QString &none) {
        if (std::none_of(values.begin(), values.end(), [](float v) { return v > 0; })) return view->show(nullptr, none);
        auto p = plot(Plot::Kind::Bars, title, side);
        p->values = values;
        p->end = block * static_cast<double>(values.size());
        view->show(p);
    };
    bars(clipping_, r.plots.clipping, r.plots.clipping_block_s, QStringLiteral("Clipping"),
         QStringLiteral("Share of clipped samples"), QStringLiteral("Not one sample of this file is clipped."));
    bars(limiting_, r.plots.limiting, r.plots.limiting_block_s, QStringLiteral("Limiting"),
         QStringLiteral("Share of samples at the limit"), QStringLiteral("This file is nowhere held at the limit."));
    wave_->show(nullptr, QStringLiteral("No limiting was found in this file, so there is nothing to show."));
    for (const auto &wave : r.plots.limited)
        zoom_->addItem(QStringLiteral("%1 to %2 s").arg(wave.start_s, 0, 'f', 2).arg(wave.end_s, 0, 'f', 2));
    zoom_->setEnabled(zoom_->count() > 0);
}

void AudioComparisonPage::exportResults() {
    if (results_.empty()) return;
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export Results"), QDir::homePath() + QStringLiteral("/audio_comparison_results.json"),
        QStringLiteral("JSON (*.json)"));
    if (path.isEmpty()) return;
    QSaveFile file(path);
    const std::string text = audio::to_json(results_, used_);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(text.data(), static_cast<qint64>(text.size())) != static_cast<qint64>(text.size()) ||
        !file.commit()) {
        QMessageBox::warning(this, QStringLiteral("Export failed"), file.errorString());
        return;
    }
    log_->append(QStringLiteral("Exported results to %1").arg(path));
    status_->setText(QStringLiteral("Exported."));
}
