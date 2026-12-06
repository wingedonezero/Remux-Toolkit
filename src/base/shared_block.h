// A block of memory the app fills and a worker program reads, without a file
// on disk and without a copy: the decoded audio of a correlation run lives
// in one.
//
// The block is anonymous (a memfd). It has no name in any folder; a worker
// reaches it through path(), which names this process's handle to it and
// works for as long as this object lives. The memory is given back when the
// last user lets go: this object's destructor here, the worker's exit there.
// If either program dies first the system frees its share, so nothing is
// ever left behind.

#ifndef RTK_BASE_SHARED_BLOCK_H
#define RTK_BASE_SHARED_BLOCK_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "base/error.h"

namespace rtk {

class SharedBlock {
  public:
    // A block of that many bytes, all zero. label shows up in the system's
    // own listings of the app's memory, nothing more.
    static Result<SharedBlock> create(size_t bytes, const std::string &label);

    SharedBlock(SharedBlock &&other) noexcept;
    SharedBlock &operator=(SharedBlock &&other) noexcept;
    SharedBlock(const SharedBlock &) = delete;
    SharedBlock &operator=(const SharedBlock &) = delete;
    ~SharedBlock();

    // Makes the block larger or smaller; what was in it up to the smaller of
    // the two sizes stays. Pointers into the block from before are no longer good.
    Result<void> resize(size_t bytes);

    std::span<uint8_t> bytes() { return {data_, size_}; }
    std::span<const uint8_t> bytes() const { return {data_, size_}; }
    size_t size() const { return size_; }

    // What another program of the same user opens to read the block.
    std::string path() const;

  private:
    SharedBlock() = default;
    void release();
    int fd_ = -1;
    uint8_t *data_ = nullptr;
    size_t size_ = 0;
};

} // namespace rtk

#endif
