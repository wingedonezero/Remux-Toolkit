#include "media/tools.h"

#include <format>

#include <unistd.h>

#include "base/process.h"

namespace rtk::media {

Result<std::string> our_program(std::string_view name) {
    std::string path = std::format("{}/{}", program_dir(), name);
    if (access(path.c_str(), X_OK) != 0)
        return fail(Msg::ToolNotFound, std::format("{} is not next to the app (expected {})", name, path));
    return path;
}

Result<std::string> installed_program(std::string_view name) {
    std::string path = find_program(name);
    if (path.empty()) return fail(Msg::ToolNotFound, std::format("{} is not installed (not found on PATH)", name));
    return path;
}

} // namespace rtk::media
