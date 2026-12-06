// Paths and folders as Python's os and os.path have them. The tools are
// ports of Python code and have to name, sort and list files the same way,
// and the obvious C++ calls differ in the edge cases (what counts as an
// extension, which entries of a folder are "files"). Each function here is
// the Python call named in its comment. All text is UTF-8; a path is bytes.

#ifndef RTK_BASE_PYOS_H
#define RTK_BASE_PYOS_H

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rtk::py {

// os.path.splitext(path): (root, extension). The extension starts at the
// last dot of the last component, unless only dots come before it there.
std::pair<std::string, std::string> splitext(std::string_view path);

// os.path.basename, os.path.dirname, os.path.join(a, b).
std::string basename(std::string_view path);
std::string dirname(std::string_view path);
std::string join(std::string_view a, std::string_view b);

// os.path.isdir, os.path.isfile (both follow links), os.path.islink.
bool isdir(const std::string &path);
bool isfile(const std::string &path);
bool islink(const std::string &path);

// os.path.getsize; nothing when the file cannot be asked (errno says why).
std::optional<std::uint64_t> getsize(const std::string &path);

// os.path.realpath(path).
std::string realpath(const std::string &path);

// What os.walk makes of one folder: the names in it that are folders (a link
// to a folder is one too) and every other name, each list sorted as
// sorted() sorts them. A folder that cannot be read is empty, as os.walk
// passes over it. `readable`, when given, says whether it could be read.
struct Listing {
    std::vector<std::string> dirs;
    std::vector<std::string> files;
};
Listing listdir_walk(const std::string &path, bool *readable = nullptr);

// str(OSError): "[Errno 2] No such file or directory: '/the/path'".
std::string oserror_text(int error, std::string_view path);

} // namespace rtk::py

#endif
