// The worker's view of a block of numbers it fills for the app: mapped for
// writing from a path, which is either an ordinary file of that size or the
// app's shared memory block (base/shared_block.h). The mapping ends with the
// object, and with the worker at the latest.
#ifndef RTK_GPU_OUTPUT_H
#define RTK_GPU_OUTPUT_H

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

class Output {
  public:
    // Throws when the path cannot be written or holds fewer than `bytes` bytes.
    Output(const std::string &path, size_t bytes) : size_(bytes) {
        const int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) throw std::runtime_error("cannot open " + path + " for writing: " + std::strerror(errno));
        struct stat info{};
        if (::fstat(fd, &info) != 0 || static_cast<size_t>(info.st_size) < bytes) {
            ::close(fd);
            throw std::runtime_error(path + " holds fewer than " + std::to_string(bytes) + " bytes");
        }
        if (bytes) {
            void *mapped = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            const int error = errno;
            ::close(fd);
            if (mapped == MAP_FAILED) throw std::runtime_error("cannot map " + path + ": " + std::strerror(error));
            data_ = mapped;
        } else {
            ::close(fd);
        }
    }
    ~Output() {
        if (data_) ::munmap(data_, size_);
    }
    Output(const Output &) = delete;
    Output &operator=(const Output &) = delete;

    void *data() { return data_; }
    size_t size() const { return size_; }

  private:
    void *data_ = nullptr;
    size_t size_ = 0;
};

} // namespace rtk::gpu

#endif
