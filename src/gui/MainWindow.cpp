#include "MainWindow.h"

#include <utility>

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QAction>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QPushButton>
#include <QTabBar>
#include <QTabWidget>
#include <QUrl>

#include "ToolPages.h"
#include "app/catalog.h"
#include "base/log.h"

namespace {

QString qs(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

} // namespace

MainWindow::MainWindow(rtk::Folders folders, QWidget *parent) : QMainWindow(parent), folders_(std::move(folders)) {
    setWindowTitle(QStringLiteral("Remux-Toolkit"));
    resize(1400, 900);

    tabs_ = new QTabWidget(this);
    tabs_->setTabsClosable(true);
    tabs_->setMovable(true);
    connect(tabs_, &QTabWidget::tabCloseRequested, this, [this](int index) { closeTab(index); });
    setCentralWidget(tabs_);

    QMenu *menu = menuBar()->addMenu(QStringLiteral("&Tools"));
    for (const rtk::ToolInfo &tool : rtk::tools()) {
        // a & in a title is a letter of the title, not a shortcut mark
        QString title = qs(tool.title).replace(QLatin1Char('&'), QStringLiteral("&&"));
        const bool available = tool.ported && hasToolPage(tool.id);
        if (!available) title += QStringLiteral("  (not ported yet)");
        QAction *action = menu->addAction(title);
        action->setObjectName(qs(tool.id));
        action->setEnabled(available);
        connect(action, &QAction::triggered, this, [this, &tool] { openTool(tool); });
    }
}

MainWindow::~MainWindow() = default;

bool MainWindow::openTool(const rtk::ToolInfo &tool) {
    if (auto found = open_.find(tool.id); found != open_.end()) {
        tabs_->setCurrentWidget(found->second);
        return true;
    }
    if (!hasToolPage(tool.id)) return false;
    ToolContext context{&tool, folders_.settings_file(tool.id), folders_.tool_temp(tool.id)};
    // whatever an earlier run left behind (a crash, a power cut) goes first
    if (auto r = rtk::empty_folder(context.tempFolder); !r) rtk::log_error(r.error());
    ToolPage *page = makeToolPage(context, tabs_);
    if (!page) return false;
    tabs_->setCurrentIndex(tabs_->addTab(page, qs(tool.tab)));
    open_.emplace(std::string(tool.id), page);
    rtk::log_app("tool opened: {}", tool.id);
    return true;
}

void MainWindow::clickButtons(const QStringList &steps) {
    QWidget *page = tabs_->currentWidget();
    if (!page) return;
    for (const QString &step : steps) {
        const QString what = step.section(QLatin1Char(' '), 0, 0), rest = step.section(QLatin1Char(' '), 1);
        const int n = rest.section(QLatin1Char('='), 0, 0).toInt();
        const QString value = rest.section(QLatin1Char('='), 1);
        if (what == QStringLiteral("click")) {
            for (QPushButton *button : page->findChildren<QPushButton *>())
                if (button->text() == rest) button->click();
        } else if (what == QStringLiteral("drop")) {
            // on the page's first list that takes files
            for (QAbstractItemView *list : page->findChildren<QAbstractItemView *>()) {
                if (!list->acceptDrops()) continue;
                QMimeData dropped;
                dropped.setUrls({QUrl::fromLocalFile(rest)});
                // (a drop only counts after the drag has come in)
                QDragEnterEvent enter(QPoint(5, 5), Qt::CopyAction, &dropped, Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(list->viewport(), &enter);
                QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &dropped, Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(list->viewport(), &drop);
                break;
            }
        } else if (what == QStringLiteral("fill")) {
            const auto boxes = page->findChildren<QLineEdit *>(Qt::FindChildrenRecursively);
            QList<QLineEdit *> plain; // not the text box inside a number box
            for (QLineEdit *box : boxes)
                if (!qobject_cast<QAbstractSpinBox *>(box->parentWidget())) plain.append(box);
            if (n >= 0 && n < plain.size()) plain[n]->setText(value);
        } else if (what == QStringLiteral("select")) {
            const auto lists = page->findChildren<QComboBox *>();
            if (n >= 0 && n < lists.size()) lists[n]->setCurrentIndex(value.toInt());
        }
        QCoreApplication::processEvents();
    }
}

QStringList MainWindow::controlsWithoutTooltip() const {
    QStringList missing;
    for (const auto &[id, page] : open_) {
        for (QWidget *widget : page->findChildren<QWidget *>()) {
            if (!widget->toolTip().isEmpty()) continue;
            QWidget *parent = widget->parentWidget();
            // the parts a control is built of are not controls of their own
            if (qobject_cast<QAbstractSpinBox *>(parent) || qobject_cast<QComboBox *>(parent) ||
                qobject_cast<QAbstractItemView *>(parent) || qobject_cast<QTabBar *>(parent) ||
                widget->objectName().startsWith(QLatin1String("qt_")) ||
                widget->inherits("QComboBoxPrivateContainer") || widget->inherits("QComboBoxListView") ||
                (parent && parent->inherits("QComboBoxPrivateContainer")))
                continue;
            QString text;
            if (const auto *button = qobject_cast<QAbstractButton *>(widget))
                text = button->text();
            else if (const auto *box = qobject_cast<QLineEdit *>(widget))
                text = box->placeholderText();
            else if (!qobject_cast<QComboBox *>(widget) && !qobject_cast<QAbstractSpinBox *>(widget) &&
                     !(qobject_cast<QAbstractItemView *>(widget)))
                continue;
            missing.append(QStringLiteral("%1: %2 '%3'")
                               .arg(qs(id), QString::fromLatin1(widget->metaObject()->className()), text));
        }
    }
    return missing;
}

void MainWindow::saveScreenshots(const QString &folder) {
    QDir().mkpath(folder);
    for (const auto &[id, page] : open_) {
        tabs_->setCurrentWidget(page);
        QCoreApplication::processEvents();
        page->grab().save(QStringLiteral("%1/%2.png").arg(folder, qs(id)));
        // a dialog of the page that is open
        for (QDialog *dialog : page->findChildren<QDialog *>())
            if (dialog->isVisible()) dialog->grab().save(QStringLiteral("%1/%2-dialog.png").arg(folder, qs(id)));
        // a page with tabs of its own, and tabs in those: each of them too
        int shot = 1;
        for (QTabWidget *inner : page->findChildren<QTabWidget *>()) {
            for (int i = 1; i < inner->count(); i++) {
                // the tabs this one is in, brought to the front
                for (QWidget *child = inner; child != page; child = child->parentWidget())
                    for (QTabWidget *outer : page->findChildren<QTabWidget *>())
                        if (const int at = outer->indexOf(child); at >= 0) outer->setCurrentIndex(at);
                inner->setCurrentIndex(i);
                QCoreApplication::processEvents();
                page->grab().save(QStringLiteral("%1/%2-%3.png").arg(folder, qs(id)).arg(++shot));
            }
            inner->setCurrentIndex(0);
        }
        for (QTabWidget *inner : page->findChildren<QTabWidget *>()) inner->setCurrentIndex(0);
    }
}

void MainWindow::closeTab(int index) {
    auto *page = qobject_cast<ToolPage *>(tabs_->widget(index));
    if (!page) return;
    const ToolContext context = page->context();
    page->saveSettings();
    page->shutdown();
    tabs_->removeTab(index);
    open_.erase(std::string(context.tool->id));
    delete page; // now, not when Qt next gets round to it: the tool's memory is given back here
    if (auto r = rtk::empty_folder(context.tempFolder); !r) rtk::log_error(r.error());
    rtk::log_app("tool closed: {}", context.tool->id);
}

void MainWindow::closeEvent(QCloseEvent *event) {
    while (tabs_->count() > 0) closeTab(0);
    event->accept();
}
