// Message numbers. Every warning and error the program reports carries one,
// so a line in a log can be searched for and a test can check for the exact
// message instead of matching text. Numbers are grouped in hundreds and are
// never reused; add new ones at the end of a group. A tool's own messages get
// a group of their own (1000 and up, a hundred a tool).

#ifndef RTK_BASE_MSG_H
#define RTK_BASE_MSG_H

namespace rtk {

enum class Msg : int {
    None = 0,

    // 100: settings
    SettingsFileUnreadable = 100,
    SettingsFileInvalid = 101,
    SettingBadValue = 102,
    SettingsFileWriteFailed = 103,

    // 120: files
    FileUnreadable = 120,
    FileWriteFailed = 121,
    FolderNotMade = 123,
    FolderNotCleared = 124,
    XmlUnreadable = 125,
    SharedMemoryFailed = 126,
    Cancelled = 130, // the user stopped it

    // 200: processes and external tools
    ProcessStartFailed = 200,
    ToolNotFound = 203,

    // 300: the GPU worker
    GpuWorkerMissing = 300, // rtk-gpu is not next to the app (built without torch)
    GpuWorkerFailed = 301,
    GpuWorkerCrashed = 302,
    GpuWorkerBadMessage = 303,
};

constexpr int number(Msg m) {
    return static_cast<int>(m);
}

} // namespace rtk

#endif
