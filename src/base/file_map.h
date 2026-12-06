// A file's bytes in memory without reading them in: the file is mapped, so a
// multi-gigabyte audio stream can be walked from start to end and only the
// pages touched are loaded.

#ifndef RTK_BASE_FILE_MAP_H
#define RTK_BASE_FILE_MAP_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "base/error.h"

namespace rtk {

class MappedFile {
  public:
    // Maps the whole file for reading. An empty file gives an empty span.
    // Fails with FileUnreadable when it is missing, not a file or cannot be
    // mapped.
    static Result<MappedFile> open(const std::string &path);

    MappedFile(MappedFile &&other) noexcept;
    MappedFile &operator=(MappedFile &&other) noexcept;
    MappedFile(const MappedFile &) = delete;
    MappedFile &operator=(const MappedFile &) = delete;
    ~MappedFile();

    std::span<const uint8_t> bytes() const { return {data_, size_}; }

  private:
    MappedFile() = default;
    void release();
    const uint8_t *data_ = nullptr;
    size_t size_ = 0;
};

} // namespace rtk

#endif
