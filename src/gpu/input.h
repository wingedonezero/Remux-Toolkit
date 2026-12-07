// The worker's view of a block of numbers the app prepared: mapped read-only
// from a path, which is either an ordinary file or the app's shared memory
// block (base/shared_block.h). Nothing is copied; the mapping ends with the
// object, and with the worker at the latest.

#ifndef RTK_GPU_INPUT_H
#define RTK_GPU_INPUT_H

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace rtk::gpu {

class Input {
  public:
    // Throws when the path cannot be read or holds fewer than `bytes` bytes.
    Input(const std::string &path, size_t bytes) : size_(bytes) {
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) throw std::runtime_error("cannot open " + path + ": " + std::strerror(errno));
        struct stat info{};
        if (::fstat(fd, &info) != 0 || static_cast<size_t>(info.st_size) < bytes) {
            ::close(fd);
            throw std::runtime_error(path + " holds fewer than " + std::to_string(bytes) + " bytes");
        }
        if (bytes) {
            void *mapped = ::mmap(nullptr, bytes, PROT_READ, MAP_SHARED, fd, 0);
            const int error = errno;
            ::close(fd);
            if (mapped == MAP_FAILED) throw std::runtime_error("cannot map " + path + ": " + std::strerror(error));
            data_ = mapped;
        } else {
            ::close(fd);
        }
    }
    // The whole file, however long it is.
    explicit Input(const std::string &path) {
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) throw std::runtime_error("cannot open " + path + ": " + std::strerror(errno));
        struct stat info{};
        if (::fstat(fd, &info) != 0) {
            ::close(fd);
            throw std::runtime_error("cannot read the size of " + path);
        }
        size_ = static_cast<size_t>(info.st_size);
        if (size_) {
            void *mapped = ::mmap(nullptr, size_, PROT_READ, MAP_SHARED, fd, 0);
            const int error = errno;
            ::close(fd);
            if (mapped == MAP_FAILED) throw std::runtime_error("cannot map " + path + ": " + std::strerror(error));
            data_ = mapped;
        } else {
            ::close(fd);
        }
    }
    ~Input() {
        if (data_) ::munmap(data_, size_);
    }
    Input(const Input &) = delete;
    Input &operator=(const Input &) = delete;

    const void *data() const { return data_; }
    size_t size() const { return size_; }

  private:
    void *data_ = nullptr;
    size_t size_ = 0;
};

} // namespace rtk::gpu

#endif
