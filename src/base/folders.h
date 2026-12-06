// The folders the app keeps things in, in one place. Next to the programs,
// as the Python app has them next to its launcher:
//
//   config/             what the app is set up with
//     <tool>.toml       one settings file per tool: no tool reads another's
//     logs/             the app's own log files
//   temp/               work files
//     <tool>/           one folder per tool, emptied when its tab opens and
//                       when it closes
//
// Nothing the app writes goes to the system's temp folder (/tmp may be kept
// in memory): a work file is always under temp/ here, on disk.
//
// RTK_HOME, when set, is used in place of the programs' folder (a test's own
// folders, or settings kept somewhere else).

#ifndef RTK_BASE_FOLDERS_H
#define RTK_BASE_FOLDERS_H

#include <string>
#include <string_view>

#include "base/error.h"

namespace rtk {

struct Folders {
    std::string home;   // the programs' folder, or RTK_HOME
    std::string config; // <home>/config
    std::string logs;   // <home>/config/logs
    std::string temp;   // <home>/temp

    // <config>/<tool>.toml
    std::string settings_file(std::string_view tool) const;
    // <temp>/<tool>
    std::string tool_temp(std::string_view tool) const;
};

Folders app_folders();

// Makes the folder and those above it; fine when it is already there.
Result<void> make_folder(const std::string &path);

// Removes everything inside the folder and leaves the folder itself, made if
// it was not there. A link inside is removed as a link, never followed.
Result<void> empty_folder(const std::string &path);

} // namespace rtk

#endif
