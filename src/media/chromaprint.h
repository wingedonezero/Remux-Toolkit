// An audio fingerprint by Chromaprint (libs/chromaprint): the raw
// fingerprint, one 32-bit number for about every eighth of a second, as the
// fpcalc program prints it with -raw. The only file of ours that includes
// Chromaprint's header.

#ifndef RTK_MEDIA_CHROMAPRINT_H
#define RTK_MEDIA_CHROMAPRINT_H

#include <cstdint>
#include <span>
#include <vector>

#include "base/error.h"

namespace rtk::media {

// The sample rate Chromaprint works at, with one channel: fpcalc brings its
// input to this before it fingerprints (11025 Hz).
int chromaprint_sample_rate();

// The raw fingerprint of 16-bit samples already at that rate and one channel.
// algorithm: 1 to 5, fpcalc's -algorithm (2 is its default).
Result<std::vector<std::uint32_t>> chromaprint_raw(std::span<const std::int16_t> samples, int algorithm);

} // namespace rtk::media

#endif
