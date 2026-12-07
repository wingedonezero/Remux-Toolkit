#include "media/chromaprint.h"

#include <algorithm>
#include <format>

#include <chromaprint.h>

namespace rtk::media {

int chromaprint_sample_rate() {
    return 11025;
}

Result<std::vector<std::uint32_t>> chromaprint_raw(std::span<const std::int16_t> samples, int algorithm) {
    if (algorithm < 1 || algorithm > 5)
        return fail(Msg::None, std::format("Chromaprint has no algorithm {}", algorithm));
    ChromaprintContext *ctx = chromaprint_new(algorithm - 1); // CHROMAPRINT_ALGORITHM_TEST1 is 0
    if (!ctx) return fail(Msg::None, "Chromaprint could not be started");
    std::vector<std::uint32_t> out;
    bool ok = chromaprint_start(ctx, chromaprint_sample_rate(), 1) == 1;
    // fed in pieces, as a reader hands them on
    for (std::size_t at = 0; ok && at < samples.size();) {
        const std::size_t count = std::min<std::size_t>(samples.size() - at, 1 << 16);
        ok = chromaprint_feed(ctx, samples.data() + at, static_cast<int>(count)) == 1;
        at += count;
    }
    ok = ok && chromaprint_finish(ctx) == 1;
    std::uint32_t *raw = nullptr;
    int size = 0;
    if (ok && chromaprint_get_raw_fingerprint(ctx, &raw, &size) == 1 && raw) {
        out.assign(raw, raw + size);
        chromaprint_dealloc(raw);
    } else {
        ok = false;
    }
    chromaprint_free(ctx);
    if (!ok) return fail(Msg::None, "Chromaprint could not fingerprint the audio");
    return out;
}

} // namespace rtk::media
