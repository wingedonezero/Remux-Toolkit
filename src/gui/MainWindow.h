// The window: a Tools menu and a row of tabs, one tab a tool. As the Python
// app's: a tool is opened from the menu (a second time brings its tab to the
// front), and closing the tab ends the tool and frees what it held.

#ifndef RTK_GUI_MAIN_WINDOW_H
#define RTK_GUI_MAIN_WINDOW_H

#include <map>
#include <string>

#include <QMainWindow>

#include "ToolPage.h"
#include "base/folders.h"

class QCloseEvent;
class QTabWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT

  public:
    explicit MainWindow(rtk::Folders folders, QWidget *parent = nullptr);
    ~MainWindow() override;

    // Opens the tool's tab, or brings it to the front. False when the tool
    // has no page.
    bool openTool(const rtk::ToolInfo &tool);

    // Steps done in turn on the tab in front: "click <button text>",
    // "fill <n>=<text>" (its n-th text box), "select <n>=<index>" (its n-th list).
    void clickButtons(const QStringList &steps);
    // The controls of the open pages that say nothing on hover, one line
    // each: "<tool id>: <kind> '<its text>'". A page is not done while it has any.
    QStringList controlsWithoutTooltip() const;
    // Every open tab's page saved as <folder>/<tool id>.png.
    void saveScreenshots(const QString &folder);

  protected:
    void closeEvent(QCloseEvent *event) override;

  private:
    void closeTab(int index);

    rtk::Folders folders_;
    QTabWidget *tabs_ = nullptr;
    std::map<std::string, ToolPage *, std::less<>> open_; // by tool id
};

#endif
