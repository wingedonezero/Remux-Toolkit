// remux-toolkit: the window.
//
//   remux-toolkit [--open <tool id>]... [--smoke-test]
//
// --open: the window starts with that tool's tab open.
// --screenshot <folder>: with --smoke-test, every open tool's tab is saved
// there as <tool id>.png before the window closes (so a page can be looked at
// without a screen).
// --fill <n>=<text>, --select <n>=<index>, --drop <file>, --click <button text>: with
// --smoke-test, done in the order given on the last opened tool's page once
// the window is up: its n-th text box (from 0) given that text, its n-th
// drop-down list set to that entry, the file dropped on its list of files, the
// button of that text clicked.
// --wait <ms>: how long --smoke-test waits before the screenshots and the
// close (for what a click started).
// --check-tooltips: with --smoke-test, every control of the open pages that
// says nothing on hover is printed, and the program ends with 1 if there is one.
// --smoke-test: the window is made and shown, then closed as its close
// button would close it (the tests' check that it starts, and that a tool's
// tab opens and closes).

#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QApplication>
#include <QTimer>

#include "MainWindow.h"
#include "app/catalog.h"
#include "base/crash.h"
#include "base/folders.h"
#include "base/log.h"

#if defined(__SANITIZE_ADDRESS__)
// Qt and the font libraries under it keep allocations until the process
// ends; the leak report at exit would be theirs, not ours. Every other check
// of the sanitizer stays on.
extern "C" const char *__asan_default_options() {
    return "detect_leaks=0";
}
#endif

namespace {

// What Qt itself has to say (a warning from a widget, a plugin that will not
// load) goes where every other line goes: the app log. Without this it is
// only on the terminal the program was started from.
void qtMessage(QtMsgType type, const QMessageLogContext &context, const QString &message) {
    rtk::LogLevel level = rtk::LogLevel::Info;
    switch (type) {
    case QtDebugMsg: level = rtk::LogLevel::Detail; break;
    case QtInfoMsg: level = rtk::LogLevel::Info; break;
    case QtWarningMsg: level = rtk::LogLevel::Warning; break;
    case QtCriticalMsg:
    case QtFatalMsg: level = rtk::LogLevel::Error; break;
    }
    std::string text = message.toStdString();
    if (context.category && std::string_view(context.category) != "default")
        text = std::string(context.category) + ": " + text;
    rtk::log_line({level, rtk::Msg::None, "Qt", std::move(text), false});
}

} // namespace

int main(int argc, char **argv) {
    qInstallMessageHandler(qtMessage);
    // Nobody watches the terminal of a program started from the desktop:
    // what a library writes there becomes a log line (the terminal still
    // gets it). Put back before the program ends, so nothing is lost on the way.
    struct Captured {
        Captured() {
            if (auto r = rtk::log_capture_stderr(); !r) rtk::log_error(r.error());
        }
        ~Captured() { rtk::log_release_stderr(); }
    } captured;
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("remux-toolkit"));
    QApplication::setApplicationVersion(QStringLiteral(RTK_VERSION));

    bool smokeTest = false;
    QString screenshots;
    QStringList clicks;
    bool checkTooltips = false;
    int untipped = 0;
    int wait = -1;
    std::vector<const rtk::ToolInfo *> open;
    for (int i = 1; i < argc; i++) {
        const std::string_view arg = argv[i];
        const rtk::ToolInfo *tool = arg == "--open" && i + 1 < argc ? rtk::find_tool(argv[i + 1]) : nullptr;
        if (arg == "--smoke-test") {
            smokeTest = true;
        } else if ((arg == "--click" || arg == "--fill" || arg == "--select" || arg == "--drop") && i + 1 < argc) {
            clicks.append(QString::fromLocal8Bit(argv[i]).mid(2) + QLatin1Char(' ') +
                          QString::fromLocal8Bit(argv[i + 1]));
            i++;
        } else if (arg == "--wait" && i + 1 < argc) {
            wait = QString::fromLocal8Bit(argv[++i]).toInt();
        } else if (arg == "--check-tooltips") {
            checkTooltips = true;
        } else if (arg == "--screenshot" && i + 1 < argc) {
            screenshots = QString::fromLocal8Bit(argv[++i]);
        } else if (tool) {
            open.push_back(tool);
            i++;
        } else {
            std::fprintf(stderr, "usage: remux-toolkit [--open <tool id>]... [--screenshot <folder>] [--smoke-test]\n");
            return 2;
        }
    }

    rtk::Folders folders = rtk::app_folders();
    for (const std::string *folder : {&folders.config, &folders.logs, &folders.temp})
        if (auto r = rtk::make_folder(*folder); !r) rtk::log_error(r.error());
    if (auto r = rtk::log_open_session_file(folders.logs, "remux-toolkit"); !r) rtk::log_error(r.error());
    rtk::install_crash_handler();
    rtk::log_app("remux-toolkit {} started; home {}", RTK_VERSION, folders.home);
    rtk::log_app_ready();

    int result = 0;
    {
        MainWindow window(std::move(folders));
        window.show();
        for (const rtk::ToolInfo *tool : open)
            if (!window.openTool(*tool)) rtk::log_text(rtk::LogLevel::Warning, "{} has no page yet", tool->id);
        if (smokeTest && !clicks.isEmpty()) QTimer::singleShot(100, &window, [&] { window.clickButtons(clicks); });
        if (smokeTest)
            QTimer::singleShot(wait >= 0               ? wait
                               : screenshots.isEmpty() ? 0
                                                       : 300,
                               &window, [&] {
                                   if (!screenshots.isEmpty()) window.saveScreenshots(screenshots);
                                   if (checkTooltips)
                                       for (const QString &line : window.controlsWithoutTooltip()) {
                                           std::printf("%s\n", line.toUtf8().constData());
                                           untipped++;
                                       }
                                   window.close();
                               });
        result = QApplication::exec();
    } // the window and every open tool end here
    rtk::log_app("remux-toolkit ended ({})", result);
    return untipped > 0 ? 1 : result;
}
