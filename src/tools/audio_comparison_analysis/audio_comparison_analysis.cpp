#include "tools/audio_comparison_analysis/audio_comparison_analysis.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <numeric>

#include "base/pyos.h"
#include "base/pytext.h"
#include "tools/audio_comparison_analysis/dsp.h"
#include "tools/audio_comparison_analysis/internal.h"

namespace rtk::audio_comparison_analysis {

namespace {

constexpr std::size_t kTimeColumns = 1024; // a picture over time is this wide at most

double db20(double value) {
    return 20.0 * std::log10(value);
}

// ---- level and dynamics ----

struct Dynamics {
    double peak = 0, rms = 0, dr_db = 0;
    int blocks = 0;
};
// The peak over the loudest fifth of the blocks (of the first two channels): the crest factor, as a DR meter has it.
Dynamics dynamic_range(const Sound &y, const Settings &s) {
    const std::size_t used = std::min<std::size_t>(y.channels.size(), 2);
    const auto block = static_cast<std::size_t>(s.dr_block_seconds * y.sample_rate);
    if (y.size == 0 || block == 0) return {};
    Dynamics found;
    std::vector<double> levels;
    for (std::size_t b = 0; b < std::max<std::size_t>(1, y.size / block); b++) {
        const std::size_t first = b * block, end = std::min(y.size, first + block);
        double squares = 0;
        for (std::size_t c = 0; c < used; c++)
            for (std::size_t i = first; i < end; i++) {
                const double v = static_cast<double>(y.channels[c][i]);
                squares += v * v;
            }
        const double rms = std::sqrt(squares / static_cast<double>((end - first) * used));
        if (rms > 0 && db20(rms) >= s.dr_silence_db) levels.push_back(rms);
    }
    if (levels.empty()) return {};
    std::sort(levels.begin(), levels.end(), std::greater<>());
    const std::size_t top = std::max<std::size_t>(
        1, static_cast<std::size_t>(std::ceil(static_cast<double>(levels.size()) * s.dr_top_percent)));
    found.rms = std::accumulate(levels.begin(), levels.begin() + static_cast<std::ptrdiff_t>(top), 0.0) /
                static_cast<double>(top);
    for (std::size_t c = 0; c < used; c++)
        for (std::size_t i = 0; i < y.size; i++)
            found.peak = std::max(found.peak, std::fabs(static_cast<double>(y.channels[c][i])));
    found.dr_db = db20(std::max(found.peak, 1e-12) / std::max(found.rms, 1e-12));
    found.blocks = static_cast<int>(top);
    return found;
}

// The blocks' mean level, and how far apart their quiet and loud ends are.
std::pair<double, double> loudness(std::span<const float> mono, int sr, const Settings &s) {
    const auto block = static_cast<std::size_t>(s.dr_block_seconds * sr);
    if (mono.empty() || block == 0) return {-120.0, 0.0};
    std::vector<double> levels;
    for (std::size_t b = 0; b < std::max<std::size_t>(1, mono.size() / block); b++) {
        const std::size_t first = b * block, end = std::min(mono.size(), first + block);
        double squares = 0;
        for (std::size_t i = first; i < end; i++)
            squares += static_cast<double>(mono[i]) * static_cast<double>(mono[i]);
        const double rms = std::sqrt(squares / static_cast<double>(end - first));
        if (rms > 0 && db20(rms) >= s.dr_silence_db) levels.push_back(db20(rms));
    }
    if (levels.empty()) return {-120.0, 0.0};
    const double mean = std::accumulate(levels.begin(), levels.end(), 0.0) / static_cast<double>(levels.size());
    return {mean, std::max(0.0, percentile(levels, 95) - percentile(levels, 10))};
}

double clipped_share(std::span<const Channel> channels, double threshold) {
    const auto limit = static_cast<float>(threshold);
    std::size_t clipped = 0, total = 0;
    for (const Channel &c : channels) {
        for (std::size_t i = 0; i < c.size; i++) clipped += std::fabs(c[i]) >= limit;
        total += c.size;
    }
    return total ? static_cast<double>(clipped) / static_cast<double>(total) : 0.0;
}

// ---- the spectrum ----

struct Spectrum {
    std::vector<float> mean_db; // the mean size of each bin, under the largest
    double max_power = 0;
    std::size_t frames = 0;
    std::vector<float> mel; // power, frame after frame; only when asked for
};
Spectrum spectrum(Channel y, const Settings &s, const std::vector<MelBin> *mel_bins, const std::atomic<bool> *cancel) {
    const auto n_fft = static_cast<std::size_t>(s.fft_size), hop = static_cast<std::size_t>(s.hop_length);
    Spectrum found;
    found.frames = stft_frames(y.size, n_fft, hop);
    std::vector<double> sum(n_fft / 2 + 1, 0.0);
    if (mel_bins) found.mel.assign(found.frames * mel_bins->size(), 0.0f);
    each_stft_frame(
        y, n_fft, hop,
        [&](std::size_t t, std::span<const float> magnitude) {
            for (std::size_t f = 0; f < magnitude.size(); f++) {
                sum[f] += static_cast<double>(magnitude[f]);
                found.max_power =
                    std::max(found.max_power, static_cast<double>(magnitude[f]) * static_cast<double>(magnitude[f]));
            }
            if (mel_bins)
                for (std::size_t m = 0; m < mel_bins->size(); m++) {
                    const MelBin &bin = (*mel_bins)[m];
                    float value = 0;
                    for (std::size_t i = 0; i < bin.weights.size(); i++)
                        value += bin.weights[i] * magnitude[bin.first + i] * magnitude[bin.first + i];
                    found.mel[t * mel_bins->size() + m] = value;
                }
        },
        cancel);
    std::vector<float> mean(sum.size());
    for (std::size_t f = 0; f < sum.size(); f++)
        mean[f] = static_cast<float>(sum[f] / static_cast<double>(std::max<std::size_t>(1, found.frames)));
    found.mean_db = amplitude_to_db(mean);
    return found;
}

// Each bin's level in dB under the loudest place of the whole (80 at most), as a mean over time and as a map of it.
struct Levels {
    std::vector<float> mean_db;
    Plots::Map map;
};
Levels levels_over_time(Channel y, const Settings &s, double max_power, const std::atomic<bool> *cancel) {
    const auto n_fft = static_cast<std::size_t>(s.fft_size), hop = static_cast<std::size_t>(s.hop_length);
    const std::size_t bins = n_fft / 2 + 1, frames = stft_frames(y.size, n_fft, hop);
    const auto ref = static_cast<float>(10.0 * std::log10(std::max(1e-10, max_power)));
    Levels found;
    found.map.rows = bins;
    found.map.columns = std::max<std::size_t>(1, std::min(kTimeColumns, frames));
    std::vector<double> sum(bins, 0.0), cells(bins * found.map.columns, 0.0);
    std::vector<std::size_t> count(found.map.columns, 0);
    each_stft_frame(
        y, n_fft, hop,
        [&](std::size_t t, std::span<const float> magnitude) {
            const std::size_t column = t * found.map.columns / frames;
            count[column]++;
            for (std::size_t f = 0; f < bins; f++) {
                const float db =
                    std::max(10.0f * std::log10(std::max(magnitude[f] * magnitude[f], 1e-10f)) - ref, -80.0f);
                sum[f] += static_cast<double>(db);
                cells[f * found.map.columns + column] += static_cast<double>(db);
            }
        },
        cancel);
    found.mean_db.resize(bins);
    found.map.values.resize(cells.size());
    for (std::size_t f = 0; f < bins; f++) {
        found.mean_db[f] = static_cast<float>(sum[f] / static_cast<double>(std::max<std::size_t>(1, frames)));
        for (std::size_t c = 0; c < found.map.columns; c++)
            found.map.values[f * found.map.columns + c] = static_cast<float>(
                cells[f * found.map.columns + c] / static_cast<double>(std::max<std::size_t>(1, count[c])));
    }
    return found;
}

// The mean of the bins from one frequency to another; -120 (or what is given) when there is none.
class Bands {
  public:
    Bands(const Settings &s, int sr) : width_(static_cast<double>(sr) / s.fft_size) {}
    double hz(std::size_t bin) const { return static_cast<double>(bin) * width_; }
    double mean(std::span<const float> values, double low, double high, double none = -120.0) const {
        double sum = 0;
        std::size_t count = 0;
        for (std::size_t f = 0; f < values.size(); f++)
            if (hz(f) >= low && hz(f) <= high) {
                sum += static_cast<double>(values[f]);
                count++;
            }
        return count ? sum / static_cast<double>(count) : none;
    }

  private:
    double width_;
};
constexpr double kTop = std::numeric_limits<double>::infinity();

// How much the highs are filtered away, 0 to 1: against the reference when there is one, or by the mids.
double noise_reduction(std::span<const float> db, const Bands &bands, const Settings &s,
                       const std::vector<float> *ref) {
    const double critical = bands.mean(db, 6000, 12000), low = bands.mean(db, 2000, 4000);
    if (ref) {
        const double hf_drop = bands.mean(*ref, 6000, 12000) - critical, low_drop = bands.mean(*ref, 2000, 4000) - low;
        if (hf_drop <= 0 && low_drop <= 0) return 0.0;
        const double drop = std::max(hf_drop, low_drop);
        double severity = drop < 3.0   ? drop / 15.0
                          : drop < 7.0 ? 0.2 + (drop - 3.0) / 8.0
                                       : 0.7 + std::min(0.3, (drop - 7.0) / 20.0);
        if (low_drop >= 4.0) severity = std::min(1.0, severity + 0.2);
        return std::min(1.0, severity);
    }
    const double ratio = bands.mean(db, s.dialog_band_low_hz, s.dialog_band_high_hz) - critical;
    return ratio < s.nr_ratio_db ? 0.0 : std::min(1.0, (ratio - s.nr_ratio_db) / 12.0);
}

// ---- the channels ----

// Sums of the channels and of their products: from them every mean, variance and correlation.
struct Products {
    std::vector<double> sum, product;
    std::size_t count = 0, k = 0;
    explicit Products(std::size_t channels) : sum(channels, 0.0), product(channels * channels, 0.0), k(channels) {}
    void add(std::span<const Channel> rows, std::size_t first, std::size_t end) {
        std::vector<double> v(k);
        for (std::size_t i = first; i < end; i++) {
            for (std::size_t c = 0; c < k; c++) v[c] = static_cast<double>(rows[c][i]);
            for (std::size_t a = 0; a < k; a++) {
                sum[a] += v[a];
                for (std::size_t b = a; b < k; b++) product[a * k + b] += v[a] * v[b];
            }
        }
        count += end - first;
    }
    double covariance(std::size_t a, std::size_t b) const {
        const auto n = static_cast<double>(count);
        return product[std::min(a, b) * k + std::max(a, b)] / n - sum[a] * sum[b] / (n * n);
    }
    double correlation(std::size_t a, std::size_t b) const {
        const double value = covariance(a, b) /
                             (std::sqrt(std::max(covariance(a, a), 0.0)) * std::sqrt(std::max(covariance(b, b), 0.0)));
        return std::isfinite(value) ? value : 0.0;
    }
    double rms(std::size_t a) const {
        return std::sqrt(std::max(product[a * k + a] / static_cast<double>(count), 0.0));
    }
};

bool surrounds_swapped(const Sound &ref, const Sound &y, const Settings &s) {
    if (ref.channels.size() < 5 || y.channels.size() < 5) return false;
    const std::size_t n = std::min(ref.size, y.size);
    if (n == 0) return false;
    std::vector<Channel> rows(ref.channels.begin(), ref.channels.begin() + 5);
    rows.insert(rows.end(), y.channels.begin(), y.channels.begin() + 5);
    Products products(10);
    products.add(rows, 0, n);
    int swaps = 0;
    double most = 0;
    for (std::size_t a = 0; a < 5; a++) {
        std::size_t nearest = 0;
        double best = -1;
        for (std::size_t b = 0; b < 5; b++)
            if (const double c = std::fabs(products.correlation(a, 5 + b)); c > best) {
                best = c;
                nearest = b;
            }
        swaps += nearest != a;
        most = std::max(most, best);
    }
    return swaps > 0 && most >= s.channel_swap_corr_threshold;
}

// Is a multichannel track a mono or stereo one spread out? Judged by which channels are copies of which, over every
// second of it that is not silent.
void judge_channels(const Sound &y, const std::map<std::string, std::size_t> &names, const Settings &s, Result &r) {
    const std::size_t k = y.channels.size();
    if (k < 3 || y.size == 0) return;
    Products products(k);
    const auto second = static_cast<std::size_t>(y.sample_rate);
    for (std::size_t first = 0; first < y.size; first += second) {
        const std::size_t end = std::min(y.size, first + second);
        double squares = 0;
        for (const Channel &c : y.channels)
            for (std::size_t i = first; i < end; i++) squares += static_cast<double>(c[i]) * static_cast<double>(c[i]);
        if (db20(std::max(std::sqrt(squares / static_cast<double>((end - first) * k)), 1e-12)) < s.dr_silence_db)
            continue;
        products.add(y.channels, first, end);
    }
    if (products.count < second * 5) return;
    for (std::size_t c = 0; c < k; c++) r.channel_rms_db.push_back(db20(std::max(products.rms(c), 1e-12)));

    const double limit = s.pair_corr_fake_threshold;
    const auto at = [&](const char *name) -> std::optional<std::size_t> {
        const auto found = names.find(name);
        return found == names.end() || found->second >= k ? std::nullopt : std::optional(found->second);
    };
    const auto pair = [&](const char *a, const char *b) -> std::optional<double> {
        const auto ia = at(a), ib = at(b);
        if (!ia || !ib) return std::nullopt;
        r.channel_corr_pairs.emplace_back(std::format("{}-{}", a, b), products.correlation(*ia, *ib));
        return r.channel_corr_pairs.back().second;
    };
    const auto fronts = pair("FL", "FR"), left = pair("FC", "FL"), right = pair("FC", "FR");
    std::optional<double> surrounds;
    for (const auto &[a, b] : {std::pair("BL", "BR"), std::pair("SL", "SR")})
        if (at(a) && at(b)) {
            surrounds = pair(a, b);
            break;
        }
    // a surround that is the difference of the two fronts is a matrix upmix's
    bool matrix = false;
    const auto fl = at("FL"), fr = at("FR");
    for (const char *name : {"BL", "BR", "SL", "SR"}) {
        const auto i = at(name);
        if (!i || !fl || !fr) continue;
        const double difference =
            products.covariance(*fl, *fl) + products.covariance(*fr, *fr) - 2.0 * products.covariance(*fl, *fr);
        const double size = std::sqrt(std::max(difference, 0.0) * std::max(products.covariance(*i, *i), 0.0));
        if (size <= 1e-18) continue;
        const double value = (products.covariance(*i, *fl) - products.covariance(*i, *fr)) / size;
        r.channel_corr_pairs.emplace_back(std::format("{}-(FL-FR)", name), value);
        matrix = matrix || std::fabs(value) >= limit;
    }
    const auto lfe = at("LFE");
    const bool mono_fronts = fronts && *fronts >= limit,
               copied_center = left && right && *left >= limit && *right >= limit,
               mono_surrounds = surrounds && *surrounds >= limit;
    r.lfe_dead = lfe && r.channel_rms_db[*lfe] < s.lfe_dead_rms_db;
    r.fake_multichannel =
        (at("FC") || surrounds || lfe) && mono_fronts && (copied_center || mono_surrounds || matrix || r.lfe_dead);
    if (r.fake_multichannel) {
        r.fake_reasons.push_back(std::format("mono fronts (corr FL-FR {:.3f})", *fronts));
        if (copied_center) r.fake_reasons.push_back(std::format("duplicated center (corr FC-FL {:.3f})", *left));
    }
    // (these two are told of a track that is not fake as well)
    if (mono_surrounds) r.fake_reasons.push_back(std::format("mono/matrix surrounds (corr {:.3f})", *surrounds));
    if (matrix) r.fake_reasons.push_back("surrounds are an FL-FR difference signal (matrix upmix)");
    if (r.lfe_dead) r.fake_reasons.push_back(std::format("dead LFE ({:.0f} dB RMS)", r.channel_rms_db[*lfe]));
}

// The left and right channels' levels, and the level of the quietest tenth of their samples.
void judge_balance(const Sound &y, Result &r) {
    if (y.channels.size() < 2 || y.size == 0) return;
    double mid = 0, side = 0;
    std::array<double, 2> level{}, floor{};
    for (std::size_t i = 0; i < y.size; i++) {
        const double l = static_cast<double>(y.channels[0][i]), rr = static_cast<double>(y.channels[1][i]);
        mid += (l + rr) / 2 * ((l + rr) / 2);
        side += (l - rr) / 2 * ((l - rr) / 2);
        level[0] += l * l;
        level[1] += rr * rr;
    }
    const auto n = static_cast<double>(y.size);
    if (std::sqrt(mid / n) >= 1e-12) r.stereo_width = std::min(1.0, std::sqrt(side / n) / std::sqrt(mid / n) / 0.8);
    const auto quiet = static_cast<std::size_t>(n * 0.1);
    for (std::size_t c = 0; c < 2; c++) {
        level[c] = std::sqrt(level[c] / n);
        if (quiet == 0) continue;
        std::vector<float> sizes(y.size);
        for (std::size_t i = 0; i < y.size; i++) sizes[i] = std::fabs(y.channels[c][i]);
        std::nth_element(sizes.begin(), sizes.begin() + static_cast<std::ptrdiff_t>(quiet - 1), sizes.end());
        double sum = 0;
        for (std::size_t i = 0; i < quiet; i++) sum += static_cast<double>(sizes[i]);
        floor[c] = sum / static_cast<double>(quiet);
    }
    if (level[0] < 1e-12 || level[1] < 1e-12) return;
    r.lr_level_imbalance_db = db20(std::max(level[0], level[1]) / std::min(level[0], level[1]));
    if (floor[0] > 1e-12 && floor[1] > 1e-12)
        r.lr_noise_floor_diff_db = db20(std::max(floor[0], floor[1]) / std::min(floor[0], floor[1]));
    r.lr_imbalance_detected = r.lr_level_imbalance_db > 1.5 || r.lr_noise_floor_diff_db > 3.0;
}

// How much less bass the centre has than the reference's, or than the fronts (less 3 dB, which is as it should be).
double center_bass_loss(const Sound &y, std::optional<std::size_t> center, const Sound *ref) {
    if (!center || y.size == 0) return 0.0;
    const double half = y.sample_rate / 2.0, low = 20.0 / half, high = std::min(100.0 / half, 0.99);
    if (low >= high) return 0.0;
    const std::vector<Section> band = butter_bandpass(4, low, high);
    const auto level = [&](double squares, std::size_t n) { return std::sqrt(squares / static_cast<double>(n)); };
    const double mine = level(filter(band, y.channels[*center]), y.size);
    if (ref && *center < ref->channels.size()) {
        const double theirs = level(filter(band, ref->channels[*center]), ref->size);
        if (theirs > 1e-12 && mine > 1e-12) return std::max(0.0, db20(theirs / mine));
    }
    if (y.channels.size() >= 2) {
        const double fronts = level(filter(band, y.channels[0]) + filter(band, y.channels[1]), 2 * y.size);
        if (fronts > 1e-12 && mine > 1e-12) return std::max(0.0, db20(fronts / mine) - 3.0);
    }
    return 0.0;
}

// ---- pops, clipping, limiting ----

std::vector<double> pops(const Sound &y, const Settings &s) {
    std::vector<double> found;
    if (y.size < 2) return found;
    const auto jump = [&](std::size_t i) {
        float most = 0;
        for (const Channel &c : y.channels) most = std::max(most, std::fabs(c[i + 1] - c[i]));
        return most;
    };
    double sum = 0, squares = 0;
    for (std::size_t i = 0; i + 1 < y.size; i++) {
        const double d = static_cast<double>(jump(i));
        sum += d;
        squares += d * d;
    }
    const auto n = static_cast<double>(y.size - 1);
    const double mean = sum / n, deviation = std::sqrt(std::max(0.0, squares / n - mean * mean));
    const double limit = std::max(s.glitch_diff_threshold, mean + 6.0 * deviation);
    for (std::size_t i = 0; i + 1 < y.size; i++)
        if (static_cast<double>(jump(i)) >= limit) {
            found.push_back(static_cast<double>(i) / y.sample_rate);
            if (found.size() >= static_cast<std::size_t>(std::max(s.glitch_max_count, 1))) break;
        }
    return found;
}

void clipping_and_limiting(const Sound &y, const Settings &s, Result &r) {
    const auto limit = static_cast<float>(s.clip_threshold);
    if (const auto block = static_cast<std::size_t>(s.clip_heatmap_block_seconds * y.sample_rate); block > 0) {
        r.plots.clipping_block_s = s.clip_heatmap_block_seconds;
        for (std::size_t b = 0; b < std::max<std::size_t>(1, y.size / block); b++) {
            std::vector<Channel> part;
            const std::size_t first = b * block;
            for (const Channel &c : y.channels) part.push_back(c.from(first, std::min(block, y.size - first)));
            r.plots.clipping.push_back(static_cast<float>(clipped_share(part, s.clip_threshold)));
        }
    }
    const auto window = static_cast<std::size_t>(y.sample_rate * s.limiting_window_ms / 1000.0);
    if (window == 0 || y.size == 0) return;
    const double window_s = s.limiting_window_ms / 1000.0;
    const std::size_t per_block =
        s.limiting_heatmap_block_seconds > window_s
            ? std::max<std::size_t>(1, static_cast<std::size_t>(s.limiting_heatmap_block_seconds / window_s))
            : 1;
    r.plots.limiting_block_s = static_cast<double>(per_block) * window_s;
    for (std::size_t w = 0; w < std::max<std::size_t>(1, y.size / window); w++) {
        const std::size_t first = w * window, end = std::min(y.size, first + window);
        std::size_t held = 0;
        for (std::size_t i = first; i < end; i++)
            held += std::any_of(y.channels.begin(), y.channels.end(),
                                [&](const Channel &c) { return std::fabs(c[i]) >= limit; });
        const double share = static_cast<double>(held) / static_cast<double>(end - first);
        if (w % per_block == 0) r.plots.limiting.push_back(0.0f);
        r.plots.limiting.back() = std::max(r.plots.limiting.back(), static_cast<float>(share));
        if (share < s.limiting_ratio) continue;
        r.limiting_segments.emplace_back(static_cast<double>(first) / y.sample_rate,
                                         static_cast<double>(first + window) / y.sample_rate);
        if (r.plots.limited.size() < static_cast<std::size_t>(std::max(s.limiting_waveform_segments, 0)))
            r.plots.limited.push_back({r.limiting_segments.back().first,
                                       r.limiting_segments.back().second,
                                       {y.mono.begin() + static_cast<std::ptrdiff_t>(first),
                                        y.mono.begin() + static_cast<std::ptrdiff_t>(end)}});
    }
}

// ---- against the reference ----

struct Step {
    bool clean = false; // two level stretches (a splice); else the delays are all over the place
    double time_s = 0, delta_ms = 0;
};
double mean_distance(std::span<const double> values, double from) {
    double sum = 0;
    for (const double v : values) sum += std::fabs(v - from);
    return sum / static_cast<double>(values.size());
}
double median_distance(std::span<const double> values, double from) {
    std::vector<double> apart;
    for (const double v : values) apart.push_back(std::fabs(v - from));
    return median(std::move(apart));
}
double median_of(std::span<const double> values) {
    return median({values.begin(), values.end()});
}

// Does the delay change for good somewhere along the way?
std::optional<Step> sync_step(const std::vector<double> &off_ms, const std::vector<double> &times_s, double warn_ms) {
    const std::size_t n = off_ms.size();
    if (n < 12) return std::nullopt;
    const std::size_t side = std::max<std::size_t>(5, n / 20);
    const std::span<const double> all(off_ms);
    std::vector<double> deltas(n, 0.0);
    double most = 0;
    for (std::size_t i = side; i + side < n; i++) {
        deltas[i] = std::fabs(median_of(all.subspan(i)) - median_of(all.first(i)));
        most = std::max(most, deltas[i]);
    }
    if (most < warn_ms) return std::nullopt;
    // of the places that are as good, the one where both sides are the most of one mind
    std::size_t best = 0;
    double least = std::numeric_limits<double>::infinity();
    for (std::size_t i = 1; i < n; i++) {
        if (deltas[i] < most - 0.5) continue;
        const auto left = all.first(i), right = all.subspan(i);
        if (const double spread = mean_distance(left, median_of(left)) + mean_distance(right, median_of(right));
            spread < least) {
            least = spread;
            best = i;
        }
    }
    if (best == 0) return std::nullopt;
    const auto left = all.first(best), right = all.subspan(best);
    const double before = median_of(left), after = median_of(right);
    return Step{median_distance(left, before) <= 5.0 * warn_ms && median_distance(right, after) <= 5.0 * warn_ms,
                times_s[best], after - before};
}

// The level that brings the candidate to the reference's: the middle of what each second asks for.
double match_gain_db(std::span<const float> ref, std::span<const float> cand, int sr, double silence_db) {
    constexpr double eps = 1e-12;
    const auto level = [](std::span<const float> x) {
        double squares = 0;
        for (const float v : x) squares += static_cast<double>(v) * static_cast<double>(v);
        return std::sqrt(squares / static_cast<double>(std::max<std::size_t>(x.size(), 1)) + eps);
    };
    const auto second = static_cast<std::size_t>(sr);
    std::vector<double> ratios;
    for (std::size_t i = 0; i + second <= std::min(ref.size(), cand.size()); i += second) {
        const double a = level(ref.subspan(i, second)), b = level(cand.subspan(i, second));
        if (db20(a + eps) > silence_db && db20(b + eps) > silence_db) ratios.push_back((a + eps) / (b + eps));
    }
    if (ratios.empty()) return db20((level(ref) + eps) / (level(cand) + eps));
    return db20(median(std::move(ratios)) + eps);
}

// Is it the same sound, sample for sample, `shift` samples later?
bool same_samples(const Sound &ref, const Sound &y, std::ptrdiff_t shift) {
    if (ref.channels.size() != y.channels.size()) return false;
    const std::size_t from_ref = shift < 0 ? static_cast<std::size_t>(-shift) : 0,
                      from_y = shift > 0 ? static_cast<std::size_t>(shift) : 0;
    if (from_ref >= ref.size || from_y >= y.size) return false;
    const std::size_t n = std::min(ref.size - from_ref, y.size - from_y);
    // (a frame or two more at an end is not another sound; half of it missing is)
    if (shift == 0 && ref.size != y.size) return false;
    if (n * 10 < std::max(ref.size, y.size) * 9) return false;
    for (std::size_t c = 0; c < y.channels.size(); c++)
        for (std::size_t i = 0; i < n; i++)
            if (ref.channels[c][from_ref + i] != y.channels[c][from_y + i]) return false;
    return true;
}

std::unexpected<Error> stopped() {
    return fail(Msg::None, "Stopped.");
}

struct Reference {
    Sound sound;
    Spectrum spectrum;
    Levels levels;
    std::optional<double> pitch;
    std::vector<float> band; // 300 to 3000 Hz, what is laid over the candidates
};

std::optional<double> pitch_of(const Sound &y, const Settings &s) {
    const auto length = static_cast<std::size_t>(s.f0_segment_seconds * y.sample_rate);
    if (length == 0 || y.size == 0) return std::nullopt;
    auto start = static_cast<std::size_t>(s.f0_segment_offset_ratio * static_cast<double>(y.size));
    start = std::min(start, y.size > length ? y.size - length : 0);
    return median_pitch(channel_of(y.mono).from(start, std::min(length, y.size - start)), y.sample_rate);
}

std::vector<float> speech_band(const Sound &y) {
    const double half = y.sample_rate / 2.0;
    std::vector<float> band;
    filter(butter_bandpass(4, 300.0 / half, std::min(3000.0, half - 1.0) / half), channel_of(y.mono), &band);
    return band;
}

// The candidate laid over the reference and measured against it. Returns how far its mean spectrum is off.
double compare(const Reference &ref, const Sound &y, const Spectrum &own, const Bands &bands, const Settings &s,
               Result &r, const std::atomic<bool> *cancel) {
    const int sr = y.sample_rate;
    if (same_samples(ref.sound, y, 0)) r.same_sound = "identical";
    const Alignment laid = align_pieces(ref.band, speech_band(y), sr, cancel);
    if (cancel && cancel->load()) return 0.0;
    std::vector<double> offsets_ms, confidences;
    for (const Delay &d : laid.pieces) {
        offsets_ms.push_back(d.offset_s * 1000.0);
        confidences.push_back(d.confidence);
    }
    r.alignment_failed = laid.pieces.empty();
    r.alignment_method = "unmatched";
    if (r.alignment_failed) {
        r.alignment_warning = "SCC alignment failed to find chunks.";
    } else {
        r.alignment_confidence = median(confidences);
        const auto step = sync_step(offsets_ms, laid.times_s, s.sync_step_warn_ms);
        const bool splice = step && step->clean;
        // The delay of a piece of unrelated sound is wherever the correlation happens to peak: all over the place.
        const bool scattered = median_distance(offsets_ms, median_of(offsets_ms)) > 5.0 * s.sync_step_warn_ms;
        if (!splice && (step || scattered)) {
            r.alignment_failed = true;
            r.alignment_warning = "Not the same audio as the reference: no delay fits it as a whole";
        } else {
            r.alignment_method = "scc";
            r.alignment_offset_s = median_of(offsets_ms) / 1000.0;
            if (splice) {
                r.sync_step_detected = true;
                r.sync_step_time_s = step->time_s;
                r.sync_step_delta_ms = step->delta_ms;
                r.alignment_warning =
                    std::format("Sync step {:+.1f} ms at ~{:.0f}s; comparison past the step is unreliable",
                                step->delta_ms, step->time_s);
            }
        }
    }

    std::span<const float> aligned_ref, aligned_mine;
    std::vector<float> matched;
    if (!r.alignment_failed) {
        const auto shift = static_cast<std::ptrdiff_t>(py::round_half_even(r.alignment_offset_s * sr));
        aligned_ref =
            std::span(ref.sound.mono)
                .subspan(std::min<std::size_t>(shift < 0 ? static_cast<std::size_t>(-shift) : 0, ref.sound.size));
        aligned_mine =
            std::span(y.mono).subspan(std::min<std::size_t>(shift > 0 ? static_cast<std::size_t>(shift) : 0, y.size));
        const std::size_t n = std::min(aligned_ref.size(), aligned_mine.size());
        aligned_ref = aligned_ref.first(n);
        aligned_mine = aligned_mine.first(n);
        r.aligned_duration_s = static_cast<double>(n) / sr;
        if (r.same_sound.empty() && same_samples(ref.sound, y, shift)) {
            r.same_sound = shift == 0 ? "identical" : "shifted";
            r.same_sound_shift_s = static_cast<double>(shift) / sr;
        }
        const double gain = std::pow(10.0, match_gain_db(aligned_ref, aligned_mine, sr, s.dr_silence_db) / 20.0);
        matched.resize(n);
        for (std::size_t i = 0; i < n; i++)
            matched[i] = std::clamp(aligned_mine[i] * static_cast<float>(gain), -1.0f, 1.0f);
    }

    // the mean spectrum, candidate minus reference
    const bool use_matched = !matched.empty();
    const Spectrum mine = use_matched ? spectrum(channel_of(matched), s, nullptr, cancel)
                                      : Spectrum{own.mean_db, own.max_power, own.frames, {}};
    r.plots.difference_db.resize(mine.mean_db.size());
    double off = 0;
    std::size_t counted = 0;
    for (std::size_t f = 0; f < mine.mean_db.size(); f++) {
        r.plots.difference_db[f] = mine.mean_db[f] - ref.spectrum.mean_db[f];
        if (bands.hz(f) >= 20.0 && bands.hz(f) <= s.shelf_high_hz) {
            off += std::fabs(static_cast<double>(r.plots.difference_db[f]));
            counted++;
        }
    }

    // and over time
    Levels cand_levels, ref_levels;
    const Levels *against = &ref.levels;
    if (use_matched) {
        cand_levels = levels_over_time(channel_of(matched), s, mine.max_power, cancel);
        ref_levels = levels_over_time(channel_of(aligned_ref), s,
                                      spectrum(channel_of(aligned_ref), s, nullptr, cancel).max_power, cancel);
        against = &ref_levels;
    } else {
        cand_levels = levels_over_time(channel_of(y.mono), s, own.max_power, cancel);
    }
    std::vector<float> delta(cand_levels.mean_db.size());
    for (std::size_t f = 0; f < delta.size(); f++) delta[f] = cand_levels.mean_db[f] - against->mean_db[f];
    r.plots.delta_db = std::move(cand_levels.map);
    if (r.plots.delta_db.columns == against->map.columns)
        for (std::size_t i = 0; i < r.plots.delta_db.values.size(); i++)
            r.plots.delta_db.values[i] -= against->map.values[i];
    else
        r.plots.delta_db = {};
    r.eq_muffle_db = bands.mean(delta, s.eq_muffle_low_hz, s.eq_muffle_high_hz, 0.0);
    r.eq_boom_db =
        bands.mean(delta, s.eq_boom_center_hz - s.eq_boom_band_hz, s.eq_boom_center_hz + s.eq_boom_band_hz, 0.0);
    if (r.eq_muffle_db <= -s.eq_muffle_drop_db) r.eq_warnings.push_back("NR/Muffleness (2-7 kHz drop)");
    if (r.eq_boom_db >= s.eq_boom_boost_db) r.eq_warnings.push_back("Boominess (~120 Hz boost)");
    return counted ? off / static_cast<double>(counted) : 0.0;
}

// The spectrogram as the page shows it: columns of mel bins, in dB under the loudest place.
Plots::Map mel_picture(const std::vector<float> &mel, std::size_t bins, std::size_t frames) {
    Plots::Map map;
    map.rows = bins;
    map.columns = std::min(kTimeColumns, frames);
    if (frames == 0) return map;
    const float ref = 10.0f * std::log10(std::max(1e-10f, *std::max_element(mel.begin(), mel.end())));
    std::vector<double> sum(bins * map.columns, 0.0);
    std::vector<std::size_t> count(map.columns, 0);
    for (std::size_t t = 0; t < frames; t++) {
        const std::size_t column = t * map.columns / frames;
        count[column]++;
        for (std::size_t m = 0; m < bins; m++)
            sum[m * map.columns + column] +=
                static_cast<double>(std::max(10.0f * std::log10(std::max(1e-10f, mel[t * bins + m])) - ref, -80.0f));
    }
    map.values.resize(sum.size());
    for (std::size_t i = 0; i < sum.size(); i++)
        map.values[i] =
            static_cast<float>(sum[i] / static_cast<double>(std::max<std::size_t>(1, count[i % map.columns])));
    return map;
}

} // namespace

rtk::Result<std::vector<Result>> analyze(const std::vector<Source> &sources, std::optional<std::size_t> reference,
                                         const Settings &given, const std::string &temp_folder, const Events &events,
                                         const std::atomic<bool> *cancel) {
    Settings s = given;
    s.fft_size = static_cast<int>(
        std::bit_ceil(static_cast<unsigned>(std::max(s.fft_size, 2)))); // the transform takes these only
    s.hop_length = std::max(s.hop_length, 1);
    const auto is_stopped = [&] { return cancel && cancel->load(); };
    const auto say = [&](const std::string &text) {
        if (events.status) events.status(text);
    };
    const bool with_ref = reference && *reference < sources.size();
    const auto units = static_cast<double>(std::max<std::size_t>(1, sources.size() + (with_ref ? 1 : 0)));
    double done = 0;
    const auto tick = [&](double part) {
        if (events.progress) events.progress(std::clamp((done + part) / units, 0.0, 1.0));
    };

    Reference ref;
    if (with_ref) {
        const Source &source = sources[*reference];
        say(std::format("Loading reference: {}", short_names(sources)[*reference]));
        const auto described = describe(source, cancel);
        if (is_stopped()) return stopped();
        if (!described) return std::unexpected(described.error());
        auto sound = decode(source, *described, s.target_sample_rate, temp_folder, cancel);
        if (is_stopped()) return stopped();
        if (!sound) return std::unexpected(sound.error());
        ref.sound = std::move(*sound);
        ref.spectrum = spectrum(channel_of(ref.sound.mono), s, nullptr, cancel);
        tick(0.5);
        ref.levels = levels_over_time(channel_of(ref.sound.mono), s, ref.spectrum.max_power, cancel);
        ref.pitch = pitch_of(ref.sound, s);
        ref.band = speech_band(ref.sound);
        done += 1;
        tick(0);
    }

    const std::vector<MelBin> mel =
        mel_filters(s.target_sample_rate, static_cast<std::size_t>(s.fft_size), static_cast<std::size_t>(s.mel_bins));
    const Bands bands(s, s.target_sample_rate);
    const std::vector<std::string> names = short_names(sources);
    std::vector<Result> results;
    for (std::size_t n = 0; n < sources.size(); n++) {
        if (is_stopped()) return stopped();
        const Source &source = sources[n];
        const bool is_ref = with_ref && n == *reference;
        say(std::format("Analysing {}  [{}/{}]", names[n], n + 1, sources.size()));
        const auto described = describe(source, cancel);
        if (is_stopped()) return stopped();
        if (!described) return std::unexpected(described.error());
        Sound own;
        if (!is_ref) {
            auto sound = decode(source, *described, s.target_sample_rate, temp_folder, cancel);
            if (is_stopped()) return stopped();
            if (!sound) return std::unexpected(sound.error());
            own = std::move(*sound);
        }
        const Sound &y = is_ref ? ref.sound : own;
        tick(0.15);

        Result r;
        r.source = n;
        r.path = source.path;
        r.name = names[n];
        r.stream = described->track.index;
        r.track = described->track.label();
        r.is_reference = is_ref;
        r.has_reference = with_ref;
        r.duration_s = static_cast<double>(y.size) / y.sample_rate;
        r.sample_rate = y.sample_rate;
        r.channels = static_cast<int>(y.channels.size());
        r.codec_name = described->codec_long_name.empty() ? described->codec_name : described->codec_long_name;
        r.codec_profile = described->profile;
        r.is_lossless = is_lossless_codec(described->codec_name, described->profile);
        r.start_s = described->track.start_s;
        r.dialnorm = read_dialnorm(source, *described, cancel);

        r.decode_errors = y.decode_errors;
        r.container_duration_s = described->duration_s.value_or(0);
        r.duration_mismatch_s = described->duration_s ? *described->duration_s - r.duration_s : 0.0;
        r.decode_damaged =
            r.decode_errors >= s.decode_error_limit || std::fabs(r.duration_mismatch_s) > s.decode_duration_tolerance_s;
        if (r.decode_damaged && r.decode_errors > 0)
            r.damaged_regions = damaged_regions(source, *described, r.container_duration_s, cancel);

        const Dynamics dynamics = dynamic_range(y, s);
        r.peak = dynamics.peak;
        r.rms = dynamics.rms;
        r.dr_db = dynamics.dr_db;
        r.dr_blocks_used = dynamics.blocks;
        std::tie(r.loudness_db, r.loudness_range_db) = loudness(y.mono, y.sample_rate, s);
        double peak = 0;
        for (const Channel &c : y.channels) peak = std::max(peak, true_peak(c));
        r.true_peak_db = peak > 0 ? db20(peak) : -120.0;
        if (is_stopped()) return stopped();
        tick(0.3);

        const Spectrum own_spectrum = spectrum(channel_of(y.mono), s, &mel, cancel);
        const std::vector<float> &db = own_spectrum.mean_db;
        // where it ends, and whether it ends in a step
        for (std::size_t f = 0; f < db.size(); f++)
            if (static_cast<double>(db[f]) >=
                static_cast<double>(*std::max_element(db.begin(), db.end())) - s.cutoff_db_below_peak)
                r.freq_cutoff_hz = bands.hz(f);
        const auto shelf = [&](double at) {
            return bands.mean(db, at - 1000, at) - bands.mean(db, at, s.shelf_high_hz);
        };
        r.shelf_detected = std::max(shelf(s.shelf_low_hz), shelf(s.shelf_low_hz + 1000)) >= s.shelf_drop_db;
        const bool nothing_above = bands.mean(db, s.shelf_high_hz, kTop) <= -80.0;
        r.dialog_balance_db = bands.mean(db, s.dialog_band_low_hz, s.dialog_band_high_hz) -
                              bands.mean(db, s.presence_band_low_hz, s.presence_band_high_hz);
        const std::vector<float> *ref_db = with_ref ? &ref.spectrum.mean_db : nullptr;
        r.nr_filtered = noise_reduction(db, bands, s, ref_db);
        r.glitch_timestamps = pops(y, s);
        judge_balance(y, r);
        if (is_stopped()) return stopped();
        tick(0.45);

        const auto places = channel_map(described->layout, y.channels.size());
        judge_channels(y, places, s, r);
        const auto named = [&](const char *name) {
            const auto found = places.find(name);
            return found == places.end() ? std::nullopt : std::optional(found->second);
        };
        const auto center = named("FC"), lfe = named("LFE");
        r.center_bass_loss_db = center_bass_loss(y, center, with_ref ? &ref.sound : nullptr);
        if (with_ref) r.surround_swap_detected = surrounds_swapped(ref.sound, y, s);
        if (lfe) {
            const std::vector<float> low = spectrum(y.channels[*lfe], s, nullptr, cancel).mean_db;
            r.lfe_rolloff_error =
                bands.mean(low, s.lfe_rolloff_hz, kTop) - bands.mean(low, 0, s.lfe_rolloff_hz) >= s.lfe_high_ratio_db;
        }
        if (center) {
            r.center_clipping_ratio = clipped_share(std::span(&y.channels[*center], 1), s.clip_threshold);
            r.center_nr_filtered =
                noise_reduction(spectrum(y.channels[*center], s, nullptr, cancel).mean_db, bands, s, ref_db);
        } else {
            const Channel mono = channel_of(y.mono);
            r.center_clipping_ratio = clipped_share(std::span(&mono, 1), s.clip_threshold);
            r.center_nr_filtered = r.nr_filtered;
        }
        r.center_clipping_detected = r.center_clipping_ratio >= s.clip_ratio_warn;
        r.clipping_ratio = clipped_share(y.channels, s.clip_threshold);
        r.clipping_detected = r.clipping_ratio >= s.clip_ratio_warn;
        if (y.channels.size() >= 2) {
            Products fronts(2);
            fronts.add(std::span(y.channels).first(2), 0, y.size);
            r.phase_inversion = fronts.correlation(0, 1) <= s.phase_inversion_threshold;
        }
        if (is_stopped()) return stopped();
        tick(0.6);

        // the track's own size and bitrate: of a file that holds more than it, what the file says of it
        const auto file_bytes = static_cast<double>(py::getsize(source.path).value_or(0));
        if (described->bit_rate)
            r.bitrate_kbps = *described->bit_rate / 1000.0;
        else if (described->alone && r.duration_s > 0)
            r.bitrate_kbps = file_bytes * 8 / r.duration_s / 1000.0;
        else if (described->bytes && r.duration_s > 0)
            r.bitrate_kbps = *described->bytes * 8 / r.duration_s / 1000.0;
        const double bytes = described->alone   ? file_bytes
                             : described->bytes ? *described->bytes
                             : r.bitrate_kbps   ? *r.bitrate_kbps * 1000.0 / 8 * r.duration_s
                                                : file_bytes;
        r.file_size_mb = bytes / (1024.0 * 1024.0);
        const std::string extension = py::lower(py::splitext(source.path).second);
        const bool plain = extension == ".flac" || extension == ".wav" || extension == ".aiff" ||
                           extension == ".alac" || (!described->alone && r.is_lossless == true);
        if (r.bitrate_kbps && !plain)
            r.bitrate_bloat =
                *r.bitrate_kbps >
                s.bitrate_reference_kbps * std::max(0.2, std::min(r.freq_cutoff_hz / (y.sample_rate / 2.0), 1.0)) * 1.3;
        r.reencode_detected = nothing_above && r.bitrate_kbps.value_or(0) >= 128.0;

        if (with_ref) {
            const auto pitch = pitch_of(y, s);
            if (pitch && ref.pitch && *pitch > 0 && *ref.pitch > 0) {
                r.pitch_ratio = *pitch / *ref.pitch;
                const double semitones = std::pow(2.0, s.pitch_semitone_shift / 12.0);
                r.speed_shift_detected =
                    std::fabs(*r.pitch_ratio - s.pal_speed_ratio) <= s.pal_speed_ratio * s.pitch_tolerance_ratio;
                r.pitch_shift_detected = std::fabs(*r.pitch_ratio - semitones) <= semitones * s.pitch_tolerance_ratio;
            }
        }
        double off_db = 0;
        if (with_ref && !is_ref) off_db = compare(ref, y, own_spectrum, bands, s, r, cancel);
        if (is_stopped()) return stopped();
        tick(0.9);
        clipping_and_limiting(y, s, r);
        r.plots.mel_db = mel_picture(own_spectrum.mel, mel.size(), own_spectrum.frames);

        if (r.decode_damaged) {
            std::string detail;
            if (r.decode_errors) detail = std::format("{} decoder errors", r.decode_errors);
            if (std::fabs(r.duration_mismatch_s) > s.decode_duration_tolerance_s)
                detail += std::format("{}{:.1f}s of audio missing", detail.empty() ? "" : ", ",
                                      std::fabs(r.duration_mismatch_s));
            r.disqualify_reasons.push_back(detail.empty() ? "Corrupt stream" : "Corrupt stream (" + detail + ")");
        }
        if (r.fake_multichannel) {
            std::string why;
            for (const std::string &reason : r.fake_reasons) why += (why.empty() ? "" : "; ") + reason;
            r.disqualify_reasons.push_back("Fake multichannel (" + why + ")");
        }
        r.disqualified = !r.disqualify_reasons.empty();
        score_first(r, s, off_db);
        results.push_back(std::move(r));
        done += 1;
        tick(0);
    }
    score_together(results, s);
    return results;
}

} // namespace rtk::audio_comparison_analysis
