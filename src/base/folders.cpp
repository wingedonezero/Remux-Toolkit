#include "base/folders.h"

#include <cstdlib>
#include <filesystem>
#include <format>

#include "base/process.h"

namespace rtk {

namespace fs = std::filesystem;

std::string Folders::settings_file(std::string_view tool) const {
    return std::format("{}/{}.toml", config, tool);
}

std::string Folders::tool_temp(std::string_view tool) const {
    return std::format("{}/{}", temp, tool);
}

Folders app_folders() {
    Folders f;
    const char *home = std::getenv("RTK_HOME");
    f.home = home && *home ? std::string(home) : program_dir();
    f.config = f.home + "/config";
    f.logs = f.config + "/logs";
    f.temp = f.home + "/temp";
    return f;
}

Result<void> make_folder(const std::string &path) {
    std::error_code ec;
    fs::create_directories(path, ec);
    if (ec) return fail(Msg::FolderNotMade, std::format("cannot make the folder {}: {}", path, ec.message()));
    return {};
}

Result<void> empty_folder(const std::string &path) {
    if (auto made = make_folder(path); !made) return made;
    std::error_code ec;
    for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code removed;
        fs::remove_all(it->path(), removed); // a link is removed, not what it points at
        if (removed)
            return fail(Msg::FolderNotCleared,
                        std::format("cannot remove {}: {}", it->path().string(), removed.message()));
    }
    if (ec) return fail(Msg::FolderNotCleared, std::format("cannot read the folder {}: {}", path, ec.message()));
    return {};
}

} // namespace rtk
