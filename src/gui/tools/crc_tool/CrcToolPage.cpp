#include "tools/crc_tool/CrcToolPage.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <QAbstractItemView>
#include <QCheckBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QProgressBar>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextEdit>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include "Worker.h"
#include "base/log.h"
#include "base/pyos.h"
#include "tools/crc_tool/crc_tool.h"

namespace crc = rtk::crc_tool;

namespace {

QString qs(const std::string &text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}
std::string path_of(const QString &text) {
    return QFile::encodeName(text).toStdString();
}
QColor color(const char *hex) {
    return QColor(QString::fromLatin1(hex));
}
QTableWidgetItem *cell(const QString &text, const char *hex = nullptr) {
    auto *item = new QTableWidgetItem(text);
    if (hex) item->setForeground(color(hex));
    return item;
}

const QString kBarThin = QStringLiteral("QProgressBar { background: #1a2535; border: none; border-radius: 2px; }"
                                        "QProgressBar::chunk { background: qlineargradient(x1:0,y1:0,x2:1,y2:0,"
                                        " stop:0 #1a6fff, stop:1 #00d4ff); border-radius: 2px; }");
const QString kBarText = QStringLiteral("QProgressBar { background: #1a2535; border: none; border-radius: 3px;"
                                        " color: #aabbcc; font-size: 10px; text-align: center; }"
                                        "QProgressBar::chunk { background: qlineargradient(x1:0,y1:0,x2:1,y2:0,"
                                        " stop:0 #1a6fff, stop:1 #00d4ff); border-radius: 3px; }");

// ---- the drop zone ----

class DropZone : public QFrame {
  public:
    DropZone(const QString &label, bool folders, bool files, QWidget *parent = nullptr)
        : QFrame(parent), folders_(folders), files_(files) {
        setAcceptDrops(true);
        setMinimumHeight(90);
        setObjectName(QStringLiteral("DropZone"));
        auto *layout = new QVBoxLayout(this);
        layout->setAlignment(Qt::AlignCenter);
        auto *icon = new QLabel(QStringLiteral("⬇"));
        icon->setAlignment(Qt::AlignCenter);
        icon->setStyleSheet(QStringLiteral("font-size: 24px; color: #4a9eff;"));
        auto *text = new QLabel(label);
        text->setAlignment(Qt::AlignCenter);
        text->setStyleSheet(QStringLiteral("color: #8899aa; font-size: 12px;"));
        layout->addWidget(icon);
        layout->addWidget(text);
        setIdle();
    }

    std::function<void(const QStringList &)> onPaths;

  protected:
    void dragEnterEvent(QDragEnterEvent *e) override {
        if (e->mimeData()->hasUrls()) {
            e->acceptProposedAction();
            setStyleSheet(
                QStringLiteral("#DropZone { border: 2px dashed #4a9eff; border-radius: 8px; background: #0d1f30; }"));
        } else {
            e->ignore();
        }
    }
    void dragLeaveEvent(QDragLeaveEvent *) override { setIdle(); }
    void dropEvent(QDropEvent *e) override {
        setIdle();
        QStringList paths;
        for (const QUrl &url : e->mimeData()->urls()) {
            const QString p = url.toLocalFile();
            const QFileInfo info(p);
            if ((info.isFile() && files_) || (info.isDir() && folders_)) paths.append(p);
        }
        if (!paths.isEmpty() && onPaths) onPaths(paths);
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton) return;
        QStringList paths;
        if (folders_ && !files_) {
            const QString path = QFileDialog::getExistingDirectory(this, QStringLiteral("Select Folder"));
            if (!path.isEmpty()) paths.append(path);
        } else {
            paths = QFileDialog::getOpenFileNames(this, QStringLiteral("Select Files"));
        }
        if (!paths.isEmpty() && onPaths) onPaths(paths);
    }

  private:
    void setIdle() {
        setStyleSheet(
            QStringLiteral("#DropZone { border: 2px dashed #2a3a4a; border-radius: 8px; background: #0d1520; }"
                           "#DropZone:hover { border-color: #3a5a7a; background: #111d2a; }"));
    }
    bool folders_, files_;
};

QTableWidget *makeTable(const QStringList &headers) {
    auto *table = new QTableWidget(0, static_cast<int>(headers.size()));
    table->setHorizontalHeaderLabels(headers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    return table;
}

QPushButton *button(const QString &text, const char *name) {
    auto *b = new QPushButton(text);
    b->setObjectName(QString::fromLatin1(name));
    return b;
}

} // namespace

// ---- tab 1: CRC append ----

class CrcAppendTab : public QWidget {
  public:
    explicit CrcAppendTab(QWidget *parent = nullptr) : QWidget(parent) {
        auto *layout = new QVBoxLayout(this);
        layout->setSpacing(10);
        layout->setContentsMargins(12, 12, 12, 12);

        auto *drop =
            new DropZone(QStringLiteral("Drop files here to compute CRC32  •  or click to browse"), false, true);
        drop->onPaths = [this](const QStringList &paths) { addFiles(paths); };
        layout->addWidget(drop);

        table_ = makeTable({QStringLiteral("Original Name"), QStringLiteral("New Name"), QStringLiteral("CRC32"),
                            QStringLiteral("Status")});
        table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        table_->horizontalHeader()->setStretchLastSection(false);
        table_->setColumnWidth(2, 90);
        table_->setColumnWidth(3, 110);
        layout->addWidget(table_);

        auto *opts = new QHBoxLayout;
        rename = new QCheckBox(QStringLiteral("Rename files on disk"));
        rename->setChecked(true);
        rename->setStyleSheet(QStringLiteral("color: #aabbcc;"));
        rename->setToolTip(
            QStringLiteral("Checked: each file is renamed on disk to carry its CRC32, e.g.\n"
                           "\"File.mkv\" becomes \"File (ABCD1234).mkv\".\n"
                           "Unchecked: the CRC32 and the new name are only shown in the table; no file is touched.\n"
                           "A CRC already in a name is always replaced, never added to."));
        opts->addWidget(rename);
        opts->addStretch();
        auto *clear = button(QStringLiteral("Clear"), "secondary");
        clear->setToolTip(
            QStringLiteral("Empties the list (and stops a run in progress). Files already renamed stay renamed."));
        connect(clear, &QPushButton::clicked, this, [this] { clearAll(); });
        run_ = button(kRunText, "primary");
        run_->setToolTip(QStringLiteral(
            "Reads every pending file, works out its CRC32 and (if \"Rename files on disk\" is checked) renames it.\n"
            "Files already marked Done or Error are skipped. Click again while it runs to cancel."));
        drop->setToolTip(
            QStringLiteral("Drop files here, or click to choose them. Folders are not taken on this tab."));
        table_->setToolTip(QStringLiteral(
            "Original Name: the file as added.  New Name: its name with the CRC32 (or the error, if it failed).\n"
            "CRC32: the checksum of the file's contents.  Status: Pending, Hashing n%, Done or Error."));
        connect(run_, &QPushButton::clicked, this, [this] { run(); });
        opts->addWidget(clear);
        opts->addWidget(run_);
        layout->addLayout(opts);

        progress_ = new QProgressBar;
        progress_->setTextVisible(false);
        progress_->setFixedHeight(5);
        progress_->setStyleSheet(kBarThin);
        progress_->hide();
        layout->addWidget(progress_);
    }

    QCheckBox *rename = nullptr;
    Worker worker;

  private:
    inline static const QString kRunText = QStringLiteral("▶  Compute && Rename");

    void addFiles(const QStringList &paths) {
        for (const QString &p : paths) {
            if (!QFileInfo(p).isFile()) continue;
            const int row = table_->rowCount();
            table_->insertRow(row);
            const std::string path = path_of(p);
            table_->setItem(row, 0, cell(qs(rtk::py::basename(path))));
            table_->setItem(row, 1, cell(QStringLiteral("—")));
            table_->setItem(row, 2, cell(QStringLiteral("—")));
            table_->setItem(row, 3, cell(QStringLiteral("Pending"), "#6688aa"));
            rows_.push_back({row, path});
        }
    }

    void clearAll() {
        worker.stop(); // the rows a running job would report on are going
        run_->setText(kRunText);
        table_->setRowCount(0);
        rows_.clear();
        progress_->hide();
    }

    QString status(int row) const {
        const QTableWidgetItem *item = table_->item(row, 3);
        return item ? item->text() : QString();
    }

    void run() {
        if (rows_.empty()) return;
        if (worker.running()) {
            worker.cancel();
            run_->setText(kRunText);
            return;
        }
        progress_->show();
        progress_->setValue(0);
        run_->setText(QStringLiteral("■  Cancel"));

        std::vector<crc::AppendRow> work;
        for (const crc::AppendRow &row : rows_) {
            const QString s = status(row.row);
            if (s == QStringLiteral("✓ Done") || s == QStringLiteral("✗ Error")) continue;
            work.push_back(row);
        }
        const bool renameFiles = rename->isChecked();
        worker.start(
            this,
            [this, work, renameFiles](const std::atomic<bool> &cancel, const Worker::Post &post) {
                crc::AppendEvents events;
                auto last = std::make_shared<std::pair<int, int>>(-1, -1); // row, percent: said once each
                events.progress = [this, post, last](int row, int percent) {
                    if (*last == std::pair(row, percent)) return;
                    *last = {row, percent};
                    post([this, row, percent] { onProgress(row, percent); });
                };
                events.done = [this, post](int row, const std::string &, const std::string &newName,
                                           const std::string &value) {
                    post([this, row, newName, value] {
                        table_->item(row, 1)->setText(qs(newName));
                        table_->item(row, 2)->setText(qs(value));
                        table_->setItem(row, 3, cell(QStringLiteral("✓ Done"), "#00cc88"));
                    });
                };
                events.error = [this, post](int row, const std::string &error) {
                    post([this, row, error] {
                        table_->setItem(row, 3, cell(QStringLiteral("✗ Error"), "#ff4466"));
                        table_->item(row, 1)->setText(qs(error));
                    });
                };
                crc::run_append(work, renameFiles, events, &cancel);
            },
            [this] {
                run_->setText(kRunText);
                progress_->setValue(100);
                QTimer::singleShot(2000, progress_, &QWidget::hide);
            });
    }

    void onProgress(int row, int percent) {
        if (QTableWidgetItem *item = table_->item(row, 3)) {
            item->setText(QStringLiteral("Hashing %1%").arg(percent));
            item->setForeground(color("#4a9eff"));
        }
        int done = 0;
        for (const crc::AppendRow &r : rows_)
            if (status(r.row) == QStringLiteral("✓ Done")) done++;
        if (!rows_.empty())
            progress_->setValue(static_cast<int>((done + percent / 100.0) / static_cast<double>(rows_.size()) * 100));
    }

    QTableWidget *table_ = nullptr;
    QPushButton *run_ = nullptr;
    QProgressBar *progress_ = nullptr;
    std::vector<crc::AppendRow> rows_;
};

// ---- tab 2: MD5 manifest ----

class Md5ManifestTab : public QWidget {
  public:
    explicit Md5ManifestTab(QWidget *parent = nullptr) : QWidget(parent) {
        auto *layout = new QVBoxLayout(this);
        layout->setSpacing(10);
        layout->setContentsMargins(12, 12, 12, 12);

        auto *drop =
            new DropZone(QStringLiteral("Drop a FOLDER here to generate recursive MD5 manifest  •  or click to browse"),
                         true, false);
        drop->onPaths = [this](const QStringList &paths) { setFolder(paths); };
        layout->addWidget(drop);

        auto *folderRow = new QHBoxLayout;
        folderRow->addWidget(new QLabel(QStringLiteral("Folder:")));
        folderLabel_ = new QLabel(QStringLiteral("None selected"));
        folderLabel_->setStyleSheet(QStringLiteral("color: #4a9eff; font-family: monospace;"));
        folderLabel_->setWordWrap(true);
        folderRow->addWidget(folderLabel_, 1);
        layout->addLayout(folderRow);

        log_ = new QTextEdit;
        log_->setReadOnly(true);
        log_->setFont(QFont(QStringLiteral("Courier New"), 10));
        log_->setStyleSheet(QStringLiteral(
            "QTextEdit { background: #080f18; color: #7aa8cc; border: 1px solid #1a2535; border-radius: 6px; }"));
        layout->addWidget(log_, 1);

        fileLabel_ = new QLabel;
        fileLabel_->setStyleSheet(QStringLiteral("color: #6688aa; font-size: 11px; font-family: monospace;"));
        layout->addWidget(fileLabel_);

        progress_ = new QProgressBar;
        progress_->setTextVisible(true);
        progress_->setFixedHeight(18);
        progress_->setStyleSheet(kBarText);
        progress_->hide();
        layout->addWidget(progress_);

        auto *buttons = new QHBoxLayout;
        buttons->addStretch();
        auto *clear = button(QStringLiteral("Clear"), "secondary");
        clear->setToolTip(QStringLiteral("Forgets the chosen folder and empties the log. Nothing on disk is changed."));
        connect(clear, &QPushButton::clicked, this, [this] { clearAll(); });
        run_ = button(kRunText, "primary");
        run_->setToolTip(
            QStringLiteral("Hashes every file in the folder and its sub-folders (existing .md5 files are left out)\n"
                           "and writes \"<folder name>.md5\" inside the folder, one \"<md5> *<path>\" line per file.\n"
                           "The manifest is written only when every file was read; cancelling writes nothing."));
        drop->setToolTip(
            QStringLiteral("Drop one folder here, or click to choose it. Files are not taken on this tab."));
        connect(run_, &QPushButton::clicked, this, [this] { run(); });
        buttons->addWidget(clear);
        buttons->addWidget(run_);
        layout->addLayout(buttons);
    }

    Worker worker;

  private:
    inline static const QString kRunText = QStringLiteral("▶  Generate MD5 Manifest");

    void log(const QString &message, const char *hex = "#7aa8cc") {
        log_->append(QStringLiteral("<span style=\"color:%1;\">%2</span>").arg(QString::fromLatin1(hex), message));
    }

    void setFolder(const QStringList &paths) {
        for (const QString &p : paths) {
            if (!QFileInfo(p).isDir()) continue;
            folder_ = path_of(p);
            folderLabel_->setText(p);
            log_->clear();
            log(QStringLiteral("\U0001F4C1 Selected: %1").arg(p), "#aabbcc");
            log(QStringLiteral("   Found %1 files to hash").arg(crc::count_files(folder_)), "#6688aa");
            return;
        }
    }

    void clearAll() {
        folder_.clear();
        folderLabel_->setText(QStringLiteral("None selected"));
        log_->clear();
        progress_->hide();
        fileLabel_->clear();
    }

    void run() {
        if (folder_.empty()) {
            QMessageBox::warning(this, QStringLiteral("No Folder"),
                                 QStringLiteral("Please drop or select a folder first."));
            return;
        }
        if (worker.running()) {
            worker.cancel();
            run_->setText(kRunText);
            return;
        }
        progress_->show();
        progress_->setValue(0);
        run_->setText(QStringLiteral("■  Cancel"));
        log_->clear();
        log(QStringLiteral("\U0001F504 Hashing all files in: %1").arg(qs(folder_)), "#4a9eff");

        const std::string folder = folder_;
        worker.start(
            this,
            [this, folder](const std::atomic<bool> &cancel, const Worker::Post &post) {
                crc::ManifestEvents events;
                auto last = std::make_shared<std::pair<std::size_t, int>>(SIZE_MAX, -1);
                events.progress = [this, post, last](std::size_t index, int percent, const std::string &name) {
                    if (*last == std::pair(index, percent)) return;
                    *last = {index, percent};
                    post([this, index, percent, name] {
                        fileLabel_->setText(QStringLiteral("[%1] %2  %3%").arg(index + 1).arg(qs(name)).arg(percent));
                        progress_->setValue(percent);
                    });
                };
                const auto made = crc::run_manifest(folder, events, &cancel);
                post([this, made] {
                    if (made) {
                        progress_->setValue(100);
                        log(QString());
                        log(QStringLiteral("✅ Manifest created: %1").arg(qs(made->manifest_path)), "#00cc88");
                        log(QStringLiteral("   Files: %1  |  Total: %2")
                                .arg(made->files)
                                .arg(qs(crc::format_size(made->bytes))),
                            "#6688aa");
                        fileLabel_->clear();
                        QTimer::singleShot(3000, progress_, &QWidget::hide);
                    } else if (made.error().code != rtk::Msg::Cancelled) {
                        log(QStringLiteral("❌ Error: %1").arg(qs(made.error().text)), "#ff4466");
                        progress_->hide();
                    }
                });
            },
            [this] { run_->setText(kRunText); });
    }

    QLabel *folderLabel_ = nullptr;
    QLabel *fileLabel_ = nullptr;
    QTextEdit *log_ = nullptr;
    QProgressBar *progress_ = nullptr;
    QPushButton *run_ = nullptr;
    std::string folder_;
};

// ---- tab 3: verify ----

class VerifyTab : public QWidget {
  public:
    explicit VerifyTab(QWidget *parent = nullptr) : QWidget(parent) {
        auto *layout = new QVBoxLayout(this);
        layout->setSpacing(10);
        layout->setContentsMargins(12, 12, 12, 12);

        auto *drop = new DropZone(QStringLiteral("Drop files with CRC in name  •  Drop .md5 manifest files  •  "
                                                 "Drop folders\nor click to browse"),
                                  true, true);
        drop->onPaths = [this](const QStringList &paths) { addItems(paths); };
        layout->addWidget(drop);

        auto *summary = new QHBoxLayout;
        total_ = badge(QStringLiteral("0 items"), "#2a3a4a", "#aabbcc");
        pass_ = badge(QStringLiteral("0 pass"), "#0a2a1a", "#00cc88");
        fail_ = badge(QStringLiteral("0 fail"), "#2a0a1a", "#ff4466");
        summary->addWidget(total_);
        summary->addWidget(pass_);
        summary->addWidget(fail_);
        summary->addStretch();
        layout->addLayout(summary);

        table_ = makeTable({QStringLiteral("File / Path"), QStringLiteral("Type"), QStringLiteral("Detail"),
                            QStringLiteral("Result")});
        table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
        table_->setColumnWidth(1, 60);
        table_->setColumnWidth(3, 90);
        layout->addWidget(table_, 1);

        progress_ = new QProgressBar;
        progress_->setTextVisible(true);
        progress_->setFixedHeight(18);
        progress_->setFormat(QStringLiteral("%v / %m files"));
        progress_->setStyleSheet(kBarText);
        progress_->hide();
        layout->addWidget(progress_);

        auto *buttons = new QHBoxLayout;
        buttons->addStretch();
        auto *clear = button(QStringLiteral("Clear"), "secondary");
        clear->setToolTip(QStringLiteral("Empties the list and the counts (and stops a run in progress)."));
        connect(clear, &QPushButton::clicked, this, [this] { clearAll(); });
        run_ = button(kRunText, "primary");
        run_->setToolTip(
            QStringLiteral("Re-reads every file and compares: a CRC file against the CRC32 in its name,\n"
                           "each line of a manifest against the file it names. Nothing is changed on disk.\n"
                           "Click again while it runs to cancel."));
        drop->setToolTip(QStringLiteral("Drop files with a CRC in their name, .md5 manifests, or folders (searched for "
                                        "both), or click to choose files.\n"
                                        "A manifest's paths are taken from the folder the manifest is in."));
        table_->setToolTip(
            QStringLiteral("Type: CRC (a file checked against its own name) or MD5 (a manifest).\n"
                           "Detail: expected and actual checksum; for a manifest, the last file checked.\n"
                           "Result: Pass, Fail, or \"No CRC\" for a file whose name carries none."));
        total_->setToolTip(
            QStringLiteral("Rows in the list: one per file with a CRC in its name, one per .md5 manifest."));
        pass_->setToolTip(QStringLiteral("Checks that passed in this run: a file whose CRC32 matches its name, or a "
                                         "manifest line whose file matches its MD5."));
        fail_->setToolTip(
            QStringLiteral("Checks that failed: a wrong checksum, a file a manifest names that is missing,\n"
                           "a file with no CRC in its name, or a manifest that could not be read."));
        connect(run_, &QPushButton::clicked, this, [this] { run(); });
        buttons->addWidget(clear);
        buttons->addWidget(run_);
        layout->addLayout(buttons);
    }

    Worker worker;

  private:
    inline static const QString kRunText = QStringLiteral("▶  Verify All");

    static QLabel *badge(const QString &text, const char *bg, const char *fg) {
        auto *label = new QLabel(text);
        label->setAlignment(Qt::AlignCenter);
        label->setFixedHeight(26);
        label->setMinimumWidth(80);
        // the border is the text's colour, a quarter as strong ("44" after it)
        const QString colour = QString::fromLatin1(fg);
        label->setStyleSheet(
            QStringLiteral("QLabel { background: ") + QString::fromLatin1(bg) + QStringLiteral("; color: ") + colour +
            QStringLiteral("; border: 1px solid ") + colour +
            QStringLiteral("44; border-radius: 4px; font-size: 12px; font-weight: bold; padding: 0 10px; }"));
        return label;
    }

    void addItems(const QStringList &paths) {
        std::vector<std::string> given;
        for (const QString &p : paths) given.push_back(path_of(p));
        for (crc::VerifyTask &task : crc::verify_tasks(given)) {
            const int row = table_->rowCount();
            table_->insertRow(row);
            table_->setItem(row, 0, cell(qs(task.path)));
            const bool isCrc = task.kind == crc::VerifyTask::Kind::Crc;
            table_->setItem(row, 1,
                            cell(isCrc ? QStringLiteral("CRC") : QStringLiteral("MD5"), isCrc ? "#4a9eff" : "#ffaa44"));
            table_->setItem(row, 2,
                            cell(isCrc ? QStringLiteral("—") : QStringLiteral("base: %1").arg(qs(task.base_dir))));
            table_->setItem(row, 3, cell(QStringLiteral("Pending"), "#6688aa"));
            tasks_.push_back(std::move(task));
        }
        total_->setText(QStringLiteral("%1 items").arg(tasks_.size()));
    }

    void clearAll() {
        worker.stop();
        run_->setText(kRunText);
        table_->setRowCount(0);
        tasks_.clear();
        total_->setText(QStringLiteral("0 items"));
        progress_->hide();
        pass_->setText(QStringLiteral("0 pass"));
        fail_->setText(QStringLiteral("0 fail"));
    }

    void run() {
        if (tasks_.empty()) return;
        if (worker.running()) {
            worker.cancel();
            run_->setText(kRunText);
            return;
        }
        for (int row = 0; row < table_->rowCount(); row++)
            table_->setItem(row, 3, cell(QStringLiteral("Pending"), "#6688aa"));
        progress_->show();
        progress_->setValue(0);
        run_->setText(QStringLiteral("■  Cancel"));
        passed_ = failed_ = 0;
        perTask_.assign(tasks_.size(), {});

        const std::vector<crc::VerifyTask> tasks = tasks_;
        worker.start(
            this,
            [this, tasks](const std::atomic<bool> &cancel, const Worker::Post &post) {
                crc::VerifyEvents events;
                events.result = [this, post](std::size_t task, const std::string &path, bool ok,
                                             const std::string &detail) {
                    post([this, task, path, ok, detail] { onResult(task, path, ok, detail); });
                };
                events.progress = [this, post](std::size_t done, std::size_t total) {
                    post([this, done, total] {
                        progress_->setMaximum(static_cast<int>(total));
                        progress_->setValue(static_cast<int>(done));
                    });
                };
                const crc::VerifyCounts counts = crc::run_verify(tasks, events, &cancel);
                post([this, counts] {
                    pass_->setText(QStringLiteral("%1 pass").arg(counts.passed));
                    fail_->setText(QStringLiteral("%1 fail").arg(counts.failed));
                    QTimer::singleShot(5000, progress_, &QWidget::hide);
                });
            },
            [this] { run_->setText(kRunText); });
    }

    // A result belongs to its own task's row: a file's to the file's, a
    // manifest line's to that manifest's (which passes when every line of it
    // so far has).
    void onResult(std::size_t task, const std::string &path, bool ok, const std::string &detail) {
        if (task >= tasks_.size()) return;
        const int row = static_cast<int>(task);
        (ok ? passed_ : failed_)++;
        (ok ? perTask_[task].first : perTask_[task].second)++;
        QString status;
        const char *hex = "#00cc88";
        if (tasks_[task].kind == crc::VerifyTask::Kind::Md5) {
            table_->item(row, 2)->setText(QStringLiteral("Last: %1 — %2").arg(qs(rtk::py::basename(path)), qs(detail)));
            status = perTask_[task].second > 0 ? QStringLiteral("✗ Fail") : QStringLiteral("✓ Pass");
            if (perTask_[task].second > 0) hex = "#ff4466";
        } else {
            table_->item(row, 2)->setText(qs(detail));
            if (ok) {
                status = QStringLiteral("✓ Pass");
            } else if (detail.find("No CRC") != std::string::npos) {
                status = QStringLiteral("⚠ No CRC");
                hex = "#ffaa00";
            } else {
                status = QStringLiteral("✗ Fail");
                hex = "#ff4466";
            }
        }
        table_->setItem(row, 3, cell(status, hex));
        pass_->setText(QStringLiteral("%1 pass").arg(passed_));
        fail_->setText(QStringLiteral("%1 fail").arg(failed_));
    }

    QLabel *total_ = nullptr, *pass_ = nullptr, *fail_ = nullptr;
    QTableWidget *table_ = nullptr;
    QProgressBar *progress_ = nullptr;
    QPushButton *run_ = nullptr;
    std::vector<crc::VerifyTask> tasks_;
    std::vector<std::pair<std::size_t, std::size_t>> perTask_; // passed, failed of each task
    std::size_t passed_ = 0, failed_ = 0;
};

// ---- the page ----

namespace {

// The Python tool's dark theme, on this page's widgets only.
const char *const kStyle = R"(
QWidget {
    background-color: #0a1420;
    color: #c8d8e8;
    font-family: "Segoe UI", "SF Pro Display", "Helvetica Neue", Arial, sans-serif;
    font-size: 13px;
}
QTabWidget::pane {
    border: 1px solid #1a2535;
    border-radius: 6px;
    background: #0d1a28;
    top: -1px;
}
QTabBar::tab {
    background: #0a1420;
    color: #6688aa;
    padding: 8px 22px;
    border: 1px solid transparent;
    border-bottom: none;
    border-radius: 5px 5px 0 0;
    margin-right: 2px;
    font-size: 12px;
    font-weight: 600;
    letter-spacing: 0.5px;
}
QTabBar::tab:selected {
    background: #0d1a28;
    color: #4a9eff;
    border-color: #1a2535;
    border-bottom: 1px solid #0d1a28;
}
QTabBar::tab:hover:!selected {
    color: #aabbcc;
    background: #0d1520;
}
QTableWidget {
    background: #080f18;
    alternate-background-color: #0a1420;
    border: 1px solid #1a2535;
    border-radius: 6px;
    gridline-color: #111d2a;
    selection-background-color: #1a3050;
    selection-color: #e0eeff;
}
QHeaderView::section {
    background: #0f1e30;
    color: #6688aa;
    padding: 6px;
    border: none;
    border-right: 1px solid #1a2535;
    border-bottom: 1px solid #1a2535;
    font-size: 11px;
    font-weight: 700;
    letter-spacing: 0.8px;
    text-transform: uppercase;
}
QTableWidget::item {
    padding: 4px 8px;
    font-family: "Consolas", "Courier New", monospace;
    font-size: 11px;
}
QPushButton {
    background: #1a2535;
    color: #aabbcc;
    border: 1px solid #2a3a50;
    border-radius: 5px;
    padding: 7px 18px;
    font-size: 12px;
    font-weight: 600;
}
QPushButton:hover {
    background: #1e2e44;
    color: #d0e8ff;
    border-color: #3a5a7a;
}
QPushButton#primary {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0,
        stop:0 #1a4fff, stop:1 #0088cc);
    color: #ffffff;
    border: none;
    padding: 7px 22px;
}
QPushButton#primary:hover {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0,
        stop:0 #2a5fff, stop:1 #00aaff);
}
QPushButton#primary:pressed {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0,
        stop:0 #1030cc, stop:1 #0066aa);
}
QPushButton#secondary {
    background: transparent;
    color: #6688aa;
    border: 1px solid #1a2535;
}
QPushButton#secondary:hover {
    color: #aabbcc;
    border-color: #2a3a50;
}
QScrollBar:vertical {
    background: #080f18; width: 8px; margin: 0;
}
QScrollBar::handle:vertical {
    background: #2a3a50; border-radius: 4px; min-height: 20px;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar:horizontal {
    background: #080f18; height: 8px; margin: 0;
}
QScrollBar::handle:horizontal {
    background: #2a3a50; border-radius: 4px; min-width: 20px;
}
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QCheckBox { color: #aabbcc; spacing: 6px; }
QCheckBox::indicator {
    width: 14px; height: 14px;
    background: #1a2535; border: 1px solid #2a3a50; border-radius: 3px;
}
QCheckBox::indicator:checked {
    background: #1a6fff; border-color: #1a6fff;
    image: none;
}
QLabel { color: #c8d8e8; }
)";

} // namespace

CrcToolPage::CrcToolPage(const ToolContext &context, QWidget *parent)
    : ToolPage(context, parent), settings_(context.settingsFile, {{"rename_files", true}}) {
    setStyleSheet(QString::fromUtf8(kStyle));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 4);
    layout->setSpacing(6);

    auto *header = new QLabel(QStringLiteral("CRC · MD5  INTEGRITY"));
    header->setStyleSheet(
        QStringLiteral("font-size: 15px; font-weight: 700; color: #4a9eff; letter-spacing: 3px; padding: 4px 0;"));
    layout->addWidget(header);

    auto *tabs = new QTabWidget;
    append_ = new CrcAppendTab;
    manifest_ = new Md5ManifestTab;
    verify_ = new VerifyTab;
    tabs->addTab(append_, QStringLiteral("① CRC Append"));
    tabs->addTab(manifest_, QStringLiteral("② MD5 Manifest"));
    tabs->addTab(verify_, QStringLiteral("③ Verify"));
    layout->addWidget(tabs, 1);

    auto *hint = new QLabel(
        QStringLiteral("Drag & drop files or folders onto each tab  •  CRC format: filename (ABCD1234).ext"));
    hint->setStyleSheet(QStringLiteral("color: #2a3a50; font-size: 10px; padding: 2px 4px;"));
    layout->addWidget(hint);

    for (const rtk::Error &problem : settings_.load()) rtk::log_error(problem);
    append_->rename->setChecked(settings_.flag("rename_files"));
}

void CrcToolPage::saveSettings() {
    settings_.set("rename_files", append_->rename->isChecked());
    if (auto r = settings_.save(); !r) rtk::log_error(r.error());
}

void CrcToolPage::shutdown() {
    append_->worker.stop();
    manifest_->worker.stop();
    verify_->worker.stop();
}
