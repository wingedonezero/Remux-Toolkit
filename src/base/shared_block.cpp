#include "base/shared_block.h"

#include <cerrno>
#include <cstring>
#include <format>
#include <utility>

#include <sys/mman.h>
#include <unistd.h>

namespace rtk {

namespace {

std::unexpected<Error> failed(const char *what, size_t bytes) {
    return fail(Msg::SharedMemoryFailed,
                std::format("cannot {} {} bytes of shared memory: {}", what, bytes, std::strerror(errno)));
}

} // namespace

Result<SharedBlock> SharedBlock::create(size_t bytes, const std::string &label) {
    SharedBlock block;
    block.fd_ = memfd_create(label.c_str(), MFD_CLOEXEC);
    if (block.fd_ < 0) return failed("create", bytes);
    if (auto sized = block.resize(bytes); !sized) return std::unexpected(sized.error());
    return block;
}

Result<void> SharedBlock::resize(size_t bytes) {
    if (ftruncate(fd_, static_cast<off_t>(bytes)) != 0) return failed("size", bytes);
    // An empty block has no mapping at all.
    if (data_ && bytes) {
        void *moved = mremap(data_, size_, bytes, MREMAP_MAYMOVE);
        if (moved == MAP_FAILED) return failed("map", bytes);
        data_ = static_cast<uint8_t *>(moved);
    } else if (data_) {
        munmap(data_, size_);
        data_ = nullptr;
    } else if (bytes) {
        void *mapped = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        if (mapped == MAP_FAILED) return failed("map", bytes);
        data_ = static_cast<uint8_t *>(mapped);
    }
    size_ = bytes;
    return {};
}

std::string SharedBlock::path() const {
    return std::format("/proc/{}/fd/{}", getpid(), fd_);
}

SharedBlock::SharedBlock(SharedBlock &&other) noexcept
    : fd_(std::exchange(other.fd_, -1)), data_(std::exchange(other.data_, nullptr)),
      size_(std::exchange(other.size_, 0)) {}

SharedBlock &SharedBlock::operator=(SharedBlock &&other) noexcept {
    if (this != &other) {
        release();
        fd_ = std::exchange(other.fd_, -1);
        data_ = std::exchange(other.data_, nullptr);
        size_ = std::exchange(other.size_, 0);
    }
    return *this;
}

SharedBlock::~SharedBlock() {
    release();
}

void SharedBlock::release() {
    if (data_) munmap(data_, size_);
    if (fd_ >= 0) close(fd_);
    data_ = nullptr;
    fd_ = -1;
    size_ = 0;
}

} // namespace rtk
