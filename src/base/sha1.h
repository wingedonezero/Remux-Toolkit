// SHA-1 (RFC 3174), for the renamer's peak fingerprints (a hash of two peaks
// is named by the SHA-1 of their text, as the Python tool names it). Not for
// anything that has to resist an attacker.

#ifndef RTK_BASE_SHA1_H
#define RTK_BASE_SHA1_H

#include <array>
#include <cstdint>
#include <string_view>

namespace rtk {

// The digest's 20 bytes.
std::array<std::uint8_t, 20> sha1(std::string_view data);

} // namespace rtk

#endif
