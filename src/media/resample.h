// Bringing a sound to another sample rate, by SoXR (libs/soxr) at its "HQ"
// quality: what the Python soxr package gives for quality="HQ".

#ifndef RTK_MEDIA_RESAMPLE_H
#define RTK_MEDIA_RESAMPLE_H

#include <span>
#include <vector>

namespace rtk::media {

// One channel. Empty when the library refuses the rates.
std::vector<float> resample_hq(std::span<const float> samples, double from, double to);

} // namespace rtk::media

#endif
