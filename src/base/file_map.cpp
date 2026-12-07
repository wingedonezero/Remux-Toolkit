#include "base/file_map.h"

#include <cerrno>
#include <cstring>
#include <format>
#include <utility>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace rtk {

Result<MappedFile> MappedFile::open(const std::string &path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return fail(Msg::FileUnreadable, std::format("cannot open {}: {}", path, std::strerror(errno)));
    struct stat info{};
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
        const std::string why = S_ISDIR(info.st_mode) ? "it is a folder" : "it is not a file";
        ::close(fd);
        return fail(Msg::FileUnreadable, std::format("cannot read {}: {}", path, why));
    }
    MappedFile file;
    file.size_ = static_cast<size_t>(info.st_size);
    if (file.size_ > 0) {
        void *where = mmap(nullptr, file.size_, PROT_READ, MAP_PRIVATE, fd, 0);
        if (where == MAP_FAILED) {
            const std::string why = std::strerror(errno);
            ::close(fd);
            return fail(Msg::FileUnreadable, std::format("cannot map {}: {}", path, why));
        }
        file.data_ = static_cast<const uint8_t *>(where);
    }
    ::close(fd); // the mapping stays valid without the descriptor
    return file;
}

MappedFile::MappedFile(MappedFile &&other) noexcept
    : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)) {}

MappedFile &MappedFile::operator=(MappedFile &&other) noexcept {
    if (this != &other) {
        release();
        data_ = std::exchange(other.data_, nullptr);
        size_ = std::exchange(other.size_, 0);
    }
    return *this;
}

MappedFile::~MappedFile() {
    release();
}

void MappedFile::release() {
    if (data_) munmap(const_cast<uint8_t *>(data_), size_);
    data_ = nullptr;
    size_ = 0;
}

} // namespace rtk
