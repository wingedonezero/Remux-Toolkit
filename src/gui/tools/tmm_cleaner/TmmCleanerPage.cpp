#include "tools/tmm_cleaner/TmmCleanerPage.h"

#include <algorithm>
#include <functional>
#include <utility>

#include <QAbstractItemView>
#include <QCheckBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTime>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "base/log.h"
#include "base/pyos.h"

namespace tmm = rtk::tmm_cleaner;

namespace {

QString qs(const std::string &text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

QStringList dirsOf(const QMimeData *mime) {
    QStringList dirs;
    if (!mime->hasUrls()) return dirs;
    for (const QUrl &url : mime->urls()) {
        const QString path = url.toLocalFile();
        if (!path.isEmpty() && QFileInfo(path).isDir()) dirs.append(path);
    }
    return dirs;
}

// The folder list (left pane): takes folders dropped on it.
class FolderDropList : public QListWidget {
  public:
    explicit FolderDropList(QWidget *parent = nullptr) : QListWidget(parent) {
        setAcceptDrops(true);
        setSelectionMode(QAbstractItemView::ExtendedSelection);
    }
    std::function<void(const QStringList &)> onFolders;

  protected:
    void dragEnterEvent(QDragEnterEvent *event) override { answer(event); }
    void dragMoveEvent(QDragMoveEvent *event) override { answer(event); }
    void dropEvent(QDropEvent *event) override {
        const QStringList dirs = dirsOf(event->mimeData());
        if (dirs.isEmpty()) {
            event->ignore();
            return;
        }
        if (onFolders) onFolders(dirs);
        event->acceptProposedAction();
    }

  private:
    static void answer(QDropEvent *event) {
        if (dirsOf(event->mimeData()).isEmpty())
            event->ignore();
        else
            event->acceptProposedAction();
    }
};

} // namespace

TmmCleanerPage::TmmCleanerPage(const ToolContext &context, QWidget *parent)
    : ToolPage(context, parent), settings_(context.settingsFile, {{"del_images", true},
                                                                  {"del_nfo", true},
                                                                  {"del_subs", false},
                                                                  {"recurse", true},
                                                                  {"remove_empty_dirs", true}}) {
    setAcceptDrops(true); // dropping anywhere on the page works too

    auto *root = new QVBoxLayout(this);

    auto *title = new QLabel(QStringLiteral("Drag TinyMediaManager folders below, scan, "
                                            "uncheck anything you want to keep, then delete."));
    QFont bold = title->font();
    bold.setBold(true);
    title->setFont(bold);
    root->addWidget(title);

    auto *opts = new QGroupBox(QStringLiteral("What to remove (everything else — media, .txt, "
                                              "no-extension files — is always kept)"));
    auto *optsLayout = new QHBoxLayout(opts);
    optImages_ = new QCheckBox(QStringLiteral("Artwork images"));
    optNfo_ = new QCheckBox(QStringLiteral(".nfo files"));
    optSubs_ = new QCheckBox(QStringLiteral("Subtitles"));
    optRecurse_ = new QCheckBox(QStringLiteral("Include sub-folders (TV seasons)"));
    optRmdirs_ = new QCheckBox(QStringLiteral("Remove emptied folders"));

    optImages_->setToolTip(QStringLiteral("Flag artwork for deletion: .jpg .jpeg .png .tbn .webp .gif .bmp\n"
                                          "(posters, fanart, banners, thumbnails)."));
    optNfo_->setToolTip(QStringLiteral("Flag .nfo metadata files for deletion."));
    optSubs_->setToolTip(QStringLiteral("Flag subtitle files for deletion: .srt .sub .ass .ssa .idx .vtt .smi\n"
                                        "Off by default: subtitles are usually wanted."));
    optRecurse_->setToolTip(QStringLiteral("Checked: sub-folders are scanned too (season folders of a TV show).\n"
                                           "Unchecked: only the files directly inside each dropped folder.\n"
                                           "Folders reached through a link are never entered."));
    optRmdirs_->setToolTip(QStringLiteral(
        "After deleting, remove sub-folders that are now empty. The dropped folder itself is never removed."));
    opts->setToolTip(QStringLiteral(
        "Only files with one of the listed extensions are ever flagged.\n"
        "Media files, .txt files, files without an extension and links are never deleted, whatever is checked.\n"
        "Changing an option rescans every folder."));
    for (const rtk::Error &problem : settings_.load()) rtk::log_error(problem);
    optImages_->setChecked(settings_.flag("del_images"));
    optNfo_->setChecked(settings_.flag("del_nfo"));
    optSubs_->setChecked(settings_.flag("del_subs"));
    optRecurse_->setChecked(settings_.flag("recurse"));
    optRmdirs_->setChecked(settings_.flag("remove_empty_dirs"));
    for (QCheckBox *box : {optImages_, optNfo_, optSubs_, optRecurse_, optRmdirs_}) {
        optsLayout->addWidget(box);
        connect(box, &QCheckBox::checkStateChanged, this, [this] { rescanAll(); });
    }
    optsLayout->addStretch(1);
    root->addWidget(opts);

    auto *splitter = new QSplitter(Qt::Horizontal);

    auto *left = new QWidget;
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addWidget(new QLabel(QStringLiteral("Dropped folders")));
    auto *list = new FolderDropList;
    list->onFolders = [this](const QStringList &dirs) { addFolders(dirs); };
    folderList_ = list;
    connect(folderList_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *current, QListWidgetItem *) {
        current_ = current ? current->data(Qt::UserRole).toByteArray().toStdString() : std::string();
        populateTree();
    });
    leftLayout->addWidget(folderList_, 1);
    auto *leftButtons = new QHBoxLayout;
    auto *add = new QPushButton(QStringLiteral("Add folder…"));
    connect(add, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getExistingDirectory(this, QStringLiteral("Choose a media folder"));
        if (!path.isEmpty()) addFolders({path});
    });
    auto *remove = new QPushButton(QStringLiteral("Remove"));
    connect(remove, &QPushButton::clicked, this, [this] { removeSelectedFolders(); });
    auto *clear = new QPushButton(QStringLiteral("Clear"));
    connect(clear, &QPushButton::clicked, this, [this] { clearAll(); });
    add->setToolTip(QStringLiteral("Choose a media folder to scan. Folders can also be dragged onto this page."));
    remove->setToolTip(QStringLiteral("Take the selected folders off the list. Nothing on disk is changed."));
    clear->setToolTip(QStringLiteral("Take every folder off the list. Nothing on disk is changed."));
    folderList_->setToolTip(QStringLiteral("The folders to clean. Select one to see the files flagged in it."));
    for (QPushButton *b : {add, remove, clear}) leftButtons->addWidget(b);
    leftLayout->addLayout(leftButtons);

    auto *right = new QWidget;
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->addWidget(new QLabel(QStringLiteral("Files flagged for deletion (uncheck to keep)")));
    tree_ = new QTreeWidget;
    tree_->setHeaderLabels({QStringLiteral("File"), QStringLiteral("Type"), QStringLiteral("Size")});
    tree_->setRootIsDecorated(false);
    tree_->setAlternatingRowColors(true);
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree_->setColumnWidth(0, 380);
    connect(tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int column) {
        Folder *folder = find(current_);
        if (column != 0 || !folder) return;
        const auto index = static_cast<std::size_t>(item->data(0, Qt::UserRole).toULongLong());
        if (index >= folder->entries.size()) return;
        folder->entries[index].checked = item->checkState(0) == Qt::Checked;
        updateLeftItem(*folder);
        updateSummary();
    });
    rightLayout->addWidget(tree_, 1);
    auto *rightButtons = new QHBoxLayout;
    auto *check = new QPushButton(QStringLiteral("Check all"));
    connect(check, &QPushButton::clicked, this, [this] { setAllChecks(true); });
    auto *uncheck = new QPushButton(QStringLiteral("Uncheck all"));
    connect(uncheck, &QPushButton::clicked, this, [this] { setAllChecks(false); });
    auto *keep = new QPushButton(QStringLiteral("Keep selected"));
    connect(keep, &QPushButton::clicked, this, [this] { setSelectedChecks(false); });
    check->setToolTip(QStringLiteral("Mark every file shown for deletion."));
    uncheck->setToolTip(QStringLiteral("Keep every file shown: none of them will be deleted."));
    keep->setToolTip(QStringLiteral("Uncheck the rows that are selected (highlighted), so those files are kept."));
    tree_->setToolTip(QStringLiteral(
        "The files flagged in the selected folder. A checked file will be deleted; uncheck it to keep it.\n"
        "Hover a file for its full path."));
    rightButtons->addWidget(check);
    rightButtons->addWidget(uncheck);
    rightButtons->addWidget(keep);
    rightButtons->addStretch(1);
    rightLayout->addLayout(rightButtons);

    splitter->addWidget(left);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({320, 720});
    root->addWidget(splitter, 1);

    auto *action = new QHBoxLayout;
    auto *scan = new QPushButton(QStringLiteral("\U0001F50D  Scan"));
    connect(scan, &QPushButton::clicked, this, [this] { rescanAll(); });
    delete_ = new QPushButton(QStringLiteral("\U0001F5D1  Delete checked — permanent"));
    delete_->setStyleSheet(QStringLiteral("QPushButton{background:#c0392b;color:white;font-weight:bold;padding:6px;}"
                                          "QPushButton:hover{background:#e74c3c;}"));
    connect(delete_, &QPushButton::clicked, this, [this] { doDelete(); });
    scan->setToolTip(
        QStringLiteral("Scan every folder on the list again with the options above. Earlier unchecks are lost."));
    delete_->setToolTip(
        QStringLiteral("Permanently delete every checked file in every folder on the list, after asking once.\n"
                       "Files are removed directly, not sent to the trash. This cannot be undone."));
    summary_ = new QLabel(QStringLiteral("Nothing scanned yet."));
    summary_->setToolTip(QStringLiteral("Checked files across all folders, and the space deleting them frees."));
    action->addWidget(scan);
    action->addWidget(delete_);
    action->addStretch(1);
    action->addWidget(summary_);
    root->addLayout(action);

    logView_ = new QPlainTextEdit;
    logView_->setReadOnly(true);
    logView_->setFixedHeight(120);
    logView_->setFont(QFont(QStringLiteral("monospace")));
    root->addWidget(logView_);

    status_ = new QLabel(QStringLiteral("Ready — drag a folder in to begin."));
    root->addWidget(status_);

    log(QStringLiteral("TMM Cleaner started. Deletion is permanent (no trash)."));
}

void TmmCleanerPage::saveSettings() {
    settings_.set("del_images", optImages_->isChecked());
    settings_.set("del_nfo", optNfo_->isChecked());
    settings_.set("del_subs", optSubs_->isChecked());
    settings_.set("recurse", optRecurse_->isChecked());
    settings_.set("remove_empty_dirs", optRmdirs_->isChecked());
    if (auto r = settings_.save(); !r) rtk::log_error(r.error());
}

void TmmCleanerPage::dragEnterEvent(QDragEnterEvent *event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void TmmCleanerPage::dropEvent(QDropEvent *event) {
    const QStringList dirs = dirsOf(event->mimeData());
    if (dirs.isEmpty()) return;
    addFolders(dirs);
    event->acceptProposedAction();
}

void TmmCleanerPage::log(const QString &message) {
    logView_->appendPlainText(
        QStringLiteral("[%1] %2").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), message));
}

tmm::Options TmmCleanerPage::options() const {
    return {optRecurse_->isChecked(), optImages_->isChecked(), optNfo_->isChecked(), optSubs_->isChecked()};
}

TmmCleanerPage::Folder *TmmCleanerPage::find(const std::string &path) {
    if (path.empty()) return nullptr;
    for (Folder &folder : folders_)
        if (folder.path == path) return &folder;
    return nullptr;
}

void TmmCleanerPage::addFolders(const QStringList &paths) {
    std::vector<std::string> added;
    for (const QString &p : paths) {
        const std::string real = rtk::py::realpath(QFile::encodeName(p).toStdString());
        if (!rtk::py::isdir(real) || find(real)) continue;
        auto *item = new QListWidgetItem;
        item->setData(Qt::UserRole, QByteArray::fromStdString(real));
        folderList_->addItem(item);
        folders_.push_back({real, {}, item});
        added.push_back(real);
    }
    for (const std::string &real : added) {
        Folder *folder = find(real);
        scanOne(*folder);
        updateLeftItem(*folder);
    }
    if (added.empty()) return;
    folderList_->setCurrentItem(find(added.back())->item);
    log(QStringLiteral("Added %1 folder(s).").arg(added.size()));
    updateSummary();
}

void TmmCleanerPage::removeSelectedFolders() {
    for (QListWidgetItem *item : folderList_->selectedItems()) {
        const std::string path = item->data(Qt::UserRole).toByteArray().toStdString();
        std::erase_if(folders_, [&](const Folder &f) { return f.path == path; });
        delete folderList_->takeItem(folderList_->row(item)); // the current item moves on: the tree follows it
    }
    if (!find(current_)) current_.clear();
    populateTree();
    updateSummary();
}

void TmmCleanerPage::clearAll() {
    folders_.clear();
    current_.clear();
    folderList_->clear();
    populateTree();
    updateSummary();
    log(QStringLiteral("Cleared all folders."));
}

void TmmCleanerPage::scanOne(Folder &folder) {
    folder.entries = tmm::scan_folder(folder.path, options());
}

void TmmCleanerPage::rescanAll() {
    if (folders_.empty()) return;
    std::size_t total = 0;
    for (Folder &folder : folders_) {
        scanOne(folder);
        updateLeftItem(folder);
        total += folder.entries.size();
    }
    populateTree();
    updateSummary();
    log(QStringLiteral("Scan complete — %1 file(s) flagged across %2 folder(s).").arg(total).arg(folders_.size()));
}

void TmmCleanerPage::updateLeftItem(Folder &folder) {
    std::string name = rtk::py::basename(folder.path);
    if (name.empty()) name = folder.path;
    if (folder.entries.empty()) {
        folder.item->setText(QStringLiteral("%1\n  (nothing to clean)").arg(qs(name)));
    } else {
        std::uint64_t size = 0;
        for (const tmm::Entry &e : folder.entries) size += e.size;
        folder.item->setText(QStringLiteral("%1\n  %2 file(s), %3")
                                 .arg(qs(name))
                                 .arg(folder.entries.size())
                                 .arg(qs(tmm::human_size(size))));
    }
    folder.item->setToolTip(qs(folder.path));
}

void TmmCleanerPage::populateTree() {
    const QSignalBlocker blocker(tree_);
    tree_->clear();
    const Folder *folder = find(current_);
    if (!folder) return;
    for (std::size_t i = 0; i < folder->entries.size(); i++) {
        const tmm::Entry &e = folder->entries[i];
        auto *item = new QTreeWidgetItem({qs(e.rel), qs(tmm::reason_label(e.reason)), qs(tmm::human_size(e.size))});
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(0, e.checked ? Qt::Checked : Qt::Unchecked);
        item->setData(0, Qt::UserRole, static_cast<qulonglong>(i));
        item->setToolTip(0, qs(e.path));
        tree_->addTopLevelItem(item);
    }
}

void TmmCleanerPage::setAllChecks(bool checked) {
    Folder *folder = find(current_);
    if (!folder) return;
    for (tmm::Entry &e : folder->entries) e.checked = checked;
    populateTree();
    updateLeftItem(*folder);
    updateSummary();
}

void TmmCleanerPage::setSelectedChecks(bool checked) {
    Folder *folder = find(current_);
    if (!folder) return;
    for (const QTreeWidgetItem *item : tree_->selectedItems()) {
        const auto index = static_cast<std::size_t>(item->data(0, Qt::UserRole).toULongLong());
        if (index < folder->entries.size()) folder->entries[index].checked = checked;
    }
    populateTree();
    updateLeftItem(*folder);
    updateSummary();
}

void TmmCleanerPage::updateSummary() {
    std::size_t count = 0;
    std::uint64_t size = 0;
    for (const Folder &folder : folders_)
        for (const tmm::Entry &e : folder.entries)
            if (e.checked) {
                count++;
                size += e.size;
            }
    summary_->setText(QStringLiteral("%1 file(s) selected · %2").arg(count).arg(qs(tmm::human_size(size))));
    delete_->setEnabled(count > 0);
}

void TmmCleanerPage::doDelete() {
    std::vector<tmm::Entry> targets;
    std::uint64_t total = 0;
    for (const Folder &folder : folders_)
        for (const tmm::Entry &e : folder.entries)
            if (e.checked) {
                targets.push_back(e);
                total += e.size;
            }
    if (targets.empty()) {
        QMessageBox::information(this, QStringLiteral("Nothing to delete"),
                                 QStringLiteral("No files are checked for deletion."));
        return;
    }
    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(QStringLiteral("Confirm permanent deletion"));
    box.setText(QStringLiteral("Permanently delete %1 file(s)?").arg(targets.size()));
    box.setInformativeText(QStringLiteral("This frees %1 and CANNOT be undone — "
                                          "files are removed directly, not sent to the trash.")
                               .arg(qs(tmm::human_size(total))));
    box.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
    box.setDefaultButton(QMessageBox::No);
    if (box.exec() != QMessageBox::Yes) {
        log(QStringLiteral("Deletion cancelled."));
        return;
    }

    std::size_t deleted = 0, errors = 0;
    std::uint64_t freed = 0;
    for (const tmm::Entry &e : targets) {
        if (auto r = tmm::remove_file(e.path); r) {
            deleted++;
            freed += e.size;
            log(QStringLiteral("deleted  %1").arg(qs(e.path)));
        } else {
            errors++;
            log(QStringLiteral("! FAILED  %1  (%2)").arg(qs(e.path), qs(r.error().text)));
        }
    }

    int removedDirs = 0;
    if (optRmdirs_->isChecked()) {
        for (const Folder &folder : folders_) removedDirs += tmm::remove_empty_dirs(folder.path);
        if (removedDirs) log(QStringLiteral("removed %1 emptied folder(s).").arg(removedDirs));
    }

    rescanAll(); // so the deleted files are gone from the lists

    QString message = QStringLiteral("Deleted %1 file(s), freed %2.").arg(deleted).arg(qs(tmm::human_size(freed)));
    if (removedDirs) message += QStringLiteral(" Removed %1 empty folder(s).").arg(removedDirs);
    if (errors) message += QStringLiteral("\n%1 file(s) could not be deleted (see log).").arg(errors);
    QString oneLine = message;
    oneLine.replace(QLatin1Char('\n'), QLatin1Char(' '));
    log(oneLine);
    status_->setText(oneLine);
    if (errors)
        QMessageBox::warning(this, QStringLiteral("Done"), message);
    else
        QMessageBox::information(this, QStringLiteral("Done"), message);
}
