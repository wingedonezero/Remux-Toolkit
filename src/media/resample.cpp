#include "media/resample.h"

#include <cmath>
#include <cstddef>

#include <soxr.h>

namespace rtk::media {

std::vector<float> resample_hq(std::span<const float> samples, double from, double to) {
    if (samples.empty() || from <= 0 || to <= 0) return {};
    std::vector<float> out(static_cast<std::size_t>(std::ceil(static_cast<double>(samples.size()) * to / from)) + 16);
    std::size_t done = 0;
    const soxr_quality_spec_t quality = soxr_quality_spec(SOXR_HQ, 0);
    const soxr_io_spec_t io = soxr_io_spec(SOXR_FLOAT32_I, SOXR_FLOAT32_I);
    if (soxr_oneshot(from, to, 1, samples.data(), samples.size(), nullptr, out.data(), out.size(), &done, &io, &quality,
                     nullptr))
        return {};
    out.resize(done);
    return out;
}

} // namespace rtk::media
