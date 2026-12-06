// MD5 (RFC 1321), for file checksums: the .md5 manifests the CRC tool writes
// and reads. Not for anything that has to resist an attacker.

#ifndef RTK_BASE_MD5_H
#define RTK_BASE_MD5_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace rtk {

class Md5 {
  public:
    Md5();
    void update(const void *data, std::size_t size);
    // The digest as 32 lower-case hex digits. The object is finished after it.
    std::string hex();

  private:
    void block(const unsigned char *p);

    std::array<std::uint32_t, 4> state_;
    std::uint64_t bytes_ = 0;
    std::array<unsigned char, 64> buffer_{};
};

} // namespace rtk

#endif
