#include "tools/video_renamer/features.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <format>
#include <numbers>

#include "base/sha1.h"
#include "media/fft.h"

namespace rtk::video_renamer {

namespace {

// ---- the spectrogram, as librosa.stft gives it ----

// |librosa.stft(y, n_fft, hop_length)|: a Hann window, the sound padded with
// n_fft / 2 zeros at either end, the transform worked in double precision
// and kept as 32-bit floats. rows[f][t], f from 0 to n_fft / 2.
struct Spectrogram {
    std::size_t bins = 0, frames = 0;
    std::vector<float> values; // bins * frames, row after row
    float &at(std::size_t f, std::size_t t) { return values[f * frames + t]; }
    float at(std::size_t f, std::size_t t) const { return values[f * frames + t]; }
};

Spectrogram spectrogram(std::span<const float> audio, std::size_t n_fft, std::size_t hop, bool power) {
    Spectrogram spec;
    spec.bins = n_fft / 2 + 1;
    spec.frames = 1 + audio.size() / hop;
    spec.values.assign(spec.bins * spec.frames, 0.0f);

    std::vector<double> window(n_fft);
    for (std::size_t n = 0; n < n_fft; n++)
        window[n] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(n) / static_cast<double>(n_fft));

    media::RealFft fft(n_fft);
    std::vector<double> frame(n_fft);
    std::vector<std::complex<double>> out(spec.bins);
    const auto pad = static_cast<std::ptrdiff_t>(n_fft / 2);
    const auto size = static_cast<std::ptrdiff_t>(audio.size());
    for (std::size_t t = 0; t < spec.frames; t++) {
        const std::ptrdiff_t start = static_cast<std::ptrdiff_t>(t * hop) - pad;
        for (std::size_t n = 0; n < n_fft; n++) {
            const std::ptrdiff_t i = start + static_cast<std::ptrdiff_t>(n);
            frame[n] = i >= 0 && i < size ? window[n] * static_cast<double>(audio[static_cast<std::size_t>(i)]) : 0.0;
        }
        fft.forward(frame, out);
        for (std::size_t f = 0; f < spec.bins; f++) {
            // the transform is rounded to 32-bit floats before its size is taken
            const float magnitude = std::hypot(static_cast<float>(out[f].real()), static_cast<float>(out[f].imag()));
            spec.at(f, t) = power ? magnitude * magnitude : magnitude;
        }
    }
    return spec;
}

// numpy.median of 32-bit floats: the middle value, or the mean of the two middle ones.
float median(std::vector<float> values) {
    if (values.empty()) return 0.0f;
    const std::size_t mid = values.size() / 2;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(mid), values.end());
    const float upper = values[mid];
    if (values.size() % 2) return upper;
    const float lower = *std::max_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(mid));
    return (lower + upper) / 2.0f;
}

// scipy.ndimage.maximum_filter(spec, size=20, mode='constant'): the largest
// value in the 20 x 20 block around each place (10 before it to 9 after it,
// either way), with nothing (zero) outside the picture.
Spectrogram maximum_filter(const Spectrogram &spec, std::ptrdiff_t size) {
    const std::ptrdiff_t before = size / 2, after = size - 1 - before;
    Spectrogram rows = spec, out = spec;
    const auto bins = static_cast<std::ptrdiff_t>(spec.bins), frames = static_cast<std::ptrdiff_t>(spec.frames);
    for (std::ptrdiff_t f = 0; f < bins; f++)
        for (std::ptrdiff_t t = 0; t < frames; t++) {
            float best = t - before < 0 || t + after >= frames
                             ? 0.0f
                             : spec.at(static_cast<std::size_t>(f), static_cast<std::size_t>(t));
            for (std::ptrdiff_t k = std::max<std::ptrdiff_t>(t - before, 0); k <= std::min(t + after, frames - 1); k++)
                best = std::max(best, spec.at(static_cast<std::size_t>(f), static_cast<std::size_t>(k)));
            rows.at(static_cast<std::size_t>(f), static_cast<std::size_t>(t)) = best;
        }
    for (std::ptrdiff_t f = 0; f < bins; f++)
        for (std::ptrdiff_t t = 0; t < frames; t++) {
            float best = f - before < 0 || f + after >= bins
                             ? 0.0f
                             : rows.at(static_cast<std::size_t>(f), static_cast<std::size_t>(t));
            for (std::ptrdiff_t k = std::max<std::ptrdiff_t>(f - before, 0); k <= std::min(f + after, bins - 1); k++)
                best = std::max(best, rows.at(static_cast<std::size_t>(k), static_cast<std::size_t>(t)));
            out.at(static_cast<std::size_t>(f), static_cast<std::size_t>(t)) = best;
        }
    return out;
}

} // namespace

std::optional<PeakFingerprint> peak_fingerprint(std::span<const float> audio, PeakKind kind) {
    constexpr std::size_t kFft = 4096, kHop = 2048;
    constexpr int kAnchorDistance = 10;
    const int zone_freq = kind == PeakKind::Peak ? 200 : 100, zone_time = kind == PeakKind::Peak ? 60 : 90;
    const std::size_t fewest = kind == PeakKind::Peak ? 10 : 20;
    if (audio.empty()) return std::nullopt;

    const Spectrogram spec = spectrogram(audio, kFft, kHop, false);
    const Spectrogram local_max = maximum_filter(spec, 20);
    const float threshold = median(spec.values) * 1.5f;

    // the peaks, by frequency and then by time (as numpy.argwhere lists them)
    struct Peak {
        int freq, time;
    };
    std::vector<Peak> peaks;
    for (std::size_t f = 0; f < spec.bins; f++)
        for (std::size_t t = 0; t < spec.frames; t++)
            if (spec.at(f, t) == local_max.at(f, t) && spec.at(f, t) > threshold)
                peaks.push_back({static_cast<int>(f), static_cast<int>(t)});
    if (peaks.size() < fewest) return std::nullopt;

    PeakFingerprint fingerprint;
    for (const Peak &anchor : peaks) {
        const int from = anchor.time + kAnchorDistance, to = from + zone_time;
        // the peaks close enough in frequency are a run of the list
        const auto first = std::lower_bound(peaks.begin(), peaks.end(), anchor.freq - zone_freq + 1,
                                            [](const Peak &p, int freq) { return p.freq < freq; });
        for (auto target = first; target != peaks.end() && target->freq < anchor.freq + zone_freq; ++target) {
            if (target->time < from || target->time >= to) continue;
            const int time_delta = target->time - anchor.time;
            const std::string text = kind == PeakKind::Peak
                                         ? std::format("{}|{}|{}", anchor.freq, target->freq, time_delta)
                                         : std::format("{}|{}|{}", anchor.freq, target->freq - anchor.freq, time_delta);
            const auto digest = sha1(text);
            fingerprint[std::string(reinterpret_cast<const char *>(digest.data()), 10)] = anchor.time;
        }
    }
    return fingerprint;
}

double compare_peaks(const PeakFingerprint &a, const PeakFingerprint &b) {
    const PeakFingerprint &small = a.size() <= b.size() ? a : b, &large = a.size() <= b.size() ? b : a;
    const bool a_is_small = &small == &a;
    std::unordered_map<int, std::size_t> offsets; // (time in b) - (time in a), and how many hashes are that far apart
    std::size_t longest = 0;
    for (const auto &[hash, time] : small) {
        const auto found = large.find(hash);
        if (found == large.end()) continue;
        const int offset = a_is_small ? found->second - time : time - found->second;
        longest = std::max(longest, ++offsets[offset]);
    }
    return small.empty() ? 0.0 : static_cast<double>(longest) / static_cast<double>(small.size());
}

std::string peak_hash_hex(const std::string &hash) {
    std::string out;
    for (const char c : hash) out += std::format("{:02x}", static_cast<unsigned char>(c));
    return out;
}

// ---- MFCC ----

namespace {

// librosa's mel scale (Slaney's): linear below 1 kHz, logarithmic above.
double hz_to_mel(double hz) {
    const double f_sp = 200.0 / 3;
    const double min_log_hz = 1000.0, min_log_mel = min_log_hz / f_sp, logstep = std::log(6.4) / 27.0;
    return hz >= min_log_hz ? min_log_mel + std::log(hz / min_log_hz) / logstep : hz / f_sp;
}
double mel_to_hz(double mel) {
    const double f_sp = 200.0 / 3;
    const double min_log_hz = 1000.0, min_log_mel = min_log_hz / f_sp, logstep = std::log(6.4) / 27.0;
    return mel >= min_log_mel ? min_log_hz * std::exp(logstep * (mel - min_log_mel)) : f_sp * mel;
}

// numpy.linspace(start, stop, count)
std::vector<double> linspace(double start, double stop, std::size_t count) {
    std::vector<double> out(count);
    const double step = count > 1 ? (stop - start) / static_cast<double>(count - 1) : 0.0;
    for (std::size_t i = 0; i < count; i++) out[i] = start + step * static_cast<double>(i);
    if (count > 1) out.back() = stop;
    return out;
}

// librosa.filters.mel(sr, n_fft, n_mels): n_mels rows of n_fft / 2 + 1 weights, 32-bit floats
std::vector<float> mel_filters(double sr, std::size_t n_fft, std::size_t n_mels) {
    const std::size_t bins = n_fft / 2 + 1;
    const std::vector<double> fftfreqs = linspace(0.0, sr / 2, bins);
    std::vector<double> mel_f = linspace(hz_to_mel(0.0), hz_to_mel(sr / 2), n_mels + 2);
    for (double &m : mel_f) m = mel_to_hz(m);
    std::vector<float> weights(n_mels * bins);
    for (std::size_t i = 0; i < n_mels; i++) {
        const double enorm = 2.0 / (mel_f[i + 2] - mel_f[i]);
        for (std::size_t f = 0; f < bins; f++) {
            const double lower = -(mel_f[i] - fftfreqs[f]) / (mel_f[i + 1] - mel_f[i]);
            const double upper = (mel_f[i + 2] - fftfreqs[f]) / (mel_f[i + 2] - mel_f[i + 1]);
            // stored as a 32-bit float, then scaled
            const auto triangle = static_cast<float>(std::max(0.0, std::min(lower, upper)));
            weights[i * bins + f] = static_cast<float>(static_cast<double>(triangle) * enorm);
        }
    }
    return weights;
}

} // namespace

std::vector<float> mfcc_features(std::span<const float> audio) {
    constexpr std::size_t kFft = 2048, kHop = 512, kMels = 128, kCoefficients = 13;
    const Spectrogram power = spectrogram(audio, kFft, kHop, true);
    const std::vector<float> filters = mel_filters(22050.0, kFft, kMels);

    // the mel spectrogram in decibels: 10 * log10(max(1e-10, S)), nothing more than 80 dB under the loudest
    std::vector<float> db(kMels * power.frames);
    float loudest = -std::numeric_limits<float>::infinity();
    for (std::size_t m = 0; m < kMels; m++)
        for (std::size_t t = 0; t < power.frames; t++) {
            double sum = 0;
            for (std::size_t f = 0; f < power.bins; f++)
                sum += static_cast<double>(filters[m * power.bins + f]) * static_cast<double>(power.at(f, t));
            const float value = 10.0f * std::log10(std::max(1e-10f, static_cast<float>(sum)));
            db[m * power.frames + t] = value;
            loudest = std::max(loudest, value);
        }
    for (float &value : db) value = std::max(value, loudest - 80.0f);

    // scipy.fftpack.dct(S, axis=-2, type=2, norm='ortho'), its first 13 rows, each averaged over time
    std::vector<float> features(kCoefficients);
    for (std::size_t k = 0; k < kCoefficients; k++) {
        const double scale =
            k == 0 ? std::sqrt(1.0 / static_cast<double>(kMels)) : std::sqrt(2.0 / static_cast<double>(kMels));
        std::vector<double> basis(kMels);
        for (std::size_t m = 0; m < kMels; m++)
            basis[m] = scale * std::cos(std::numbers::pi * static_cast<double>(k) *
                                        (2.0 * static_cast<double>(m) + 1.0) / (2.0 * static_cast<double>(kMels)));
        double total = 0;
        for (std::size_t t = 0; t < power.frames; t++) {
            double coefficient = 0;
            for (std::size_t m = 0; m < kMels; m++)
                coefficient += basis[m] * static_cast<double>(db[m * power.frames + t]);
            total += static_cast<double>(static_cast<float>(coefficient));
        }
        features[k] = static_cast<float>(total / static_cast<double>(power.frames));
    }
    return features;
}

double cosine_similarity(std::span<const float> a, std::span<const float> b) {
    double dot = 0, norm_a = 0, norm_b = 0;
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); i++) {
        dot += static_cast<double>(a[i]) * static_cast<double>(b[i]);
        norm_a += static_cast<double>(a[i]) * static_cast<double>(a[i]);
        norm_b += static_cast<double>(b[i]) * static_cast<double>(b[i]);
    }
    if (norm_a == 0 || norm_b == 0) return 0.0;
    return static_cast<double>(static_cast<float>(dot / (std::sqrt(norm_a) * std::sqrt(norm_b))));
}

// ---- pictures: Pillow's convert("L") and resize(LANCZOS), imagehash's two hashes ----

namespace {

constexpr int kPrecisionBits = 32 - 8 - 2;

double lanczos(double x) {
    const auto sinc = [](double v) {
        if (v == 0.0) return 1.0;
        v *= std::numbers::pi;
        return std::sin(v) / v;
    };
    return -3.0 <= x && x < 3.0 ? sinc(x) * sinc(x / 3) : 0.0;
}

// The weights of each output place along one direction (Pillow's precompute_coeffs and normalize_coeffs_8bpc).
struct Coefficients {
    int taps = 0;
    std::vector<int> first, count; // per output place: where its inputs start, how many there are
    std::vector<int> weights;      // taps per output place
};
Coefficients coefficients(int in_size, int out_size) {
    Coefficients c;
    const double scale = static_cast<double>(in_size) / out_size, filterscale = std::max(scale, 1.0),
                 support = 3.0 * filterscale;
    c.taps = static_cast<int>(std::ceil(support)) * 2 + 1;
    c.weights.assign(static_cast<std::size_t>(out_size) * static_cast<std::size_t>(c.taps), 0);
    std::vector<double> k(static_cast<std::size_t>(c.taps));
    for (int xx = 0; xx < out_size; xx++) {
        const double center = (xx + 0.5) * scale, ss = 1.0 / filterscale;
        int xmin = static_cast<int>(center - support + 0.5);
        if (xmin < 0) xmin = 0;
        int xmax = static_cast<int>(center + support + 0.5);
        if (xmax > in_size) xmax = in_size;
        xmax -= xmin;
        double ww = 0.0;
        for (int x = 0; x < xmax; x++) {
            k[static_cast<std::size_t>(x)] = lanczos((x + xmin - center + 0.5) * ss);
            ww += k[static_cast<std::size_t>(x)];
        }
        for (int x = 0; x < xmax; x++) {
            double w = k[static_cast<std::size_t>(x)];
            if (ww != 0.0) w /= ww;
            c.weights[static_cast<std::size_t>(xx) * static_cast<std::size_t>(c.taps) + static_cast<std::size_t>(x)] =
                w < 0 ? static_cast<int>(-0.5 + w * (1 << kPrecisionBits))
                      : static_cast<int>(0.5 + w * (1 << kPrecisionBits));
        }
        c.first.push_back(xmin);
        c.count.push_back(xmax);
    }
    return c;
}

std::uint8_t clip8(int value) {
    const int shifted = value >> kPrecisionBits;
    return static_cast<std::uint8_t>(std::clamp(shifted, 0, 255));
}

// scipy.fftpack.dct(x) of one row or column: y[k] = 2 * sum x[n] cos(pi k (2n + 1) / (2N))
void dct2(std::vector<double> &values, std::size_t n, std::size_t stride, std::size_t offset) {
    std::vector<double> in(n);
    for (std::size_t i = 0; i < n; i++) in[i] = values[offset + i * stride];
    for (std::size_t k = 0; k < n; k++) {
        double sum = 0;
        for (std::size_t i = 0; i < n; i++)
            sum += in[i] * std::cos(std::numbers::pi * static_cast<double>(k) * (2.0 * static_cast<double>(i) + 1.0) /
                                    (2.0 * static_cast<double>(n)));
        values[offset + k * stride] = 2.0 * sum;
    }
}

// bits, row after row, as hex digits (imagehash's str(hash))
std::string hex_of(const std::vector<bool> &bits) {
    std::string out;
    for (std::size_t i = 0; i < bits.size(); i += 4) {
        int digit = 0;
        for (std::size_t j = 0; j < 4; j++) digit = digit * 2 + (i + j < bits.size() && bits[i + j] ? 1 : 0);
        out += "0123456789abcdef"[digit];
    }
    return out;
}

int hex_distance(const std::string &a, const std::string &b) {
    int bits = 0;
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); i++) {
        const auto value = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
        bits += std::popcount(static_cast<unsigned>(value(a[i]) ^ value(b[i])));
    }
    return bits;
}

// numpy.mean of a few doubles: numpy adds them eight at a time
double numpy_mean(const std::vector<double> &v) {
    const std::size_t n = v.size();
    double sum = 0;
    if (n < 8) {
        for (const double x : v) sum += x;
    } else {
        double r[8];
        for (std::size_t j = 0; j < 8; j++) r[j] = v[j];
        std::size_t i = 8;
        for (; i < n - (n % 8); i += 8)
            for (std::size_t j = 0; j < 8; j++) r[j] += v[i + j];
        sum = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; i++) sum += v[i];
    }
    return sum / static_cast<double>(n);
}

} // namespace

std::vector<std::uint8_t> grey_resized(std::span<const std::uint8_t> rgb, int width, int height, int out_width,
                                       int out_height) {
    const auto w = static_cast<std::size_t>(width), h = static_cast<std::size_t>(height);
    std::vector<std::uint8_t> grey(w * h);
    for (std::size_t i = 0; i < w * h; i++)
        grey[i] = static_cast<std::uint8_t>(
            (rgb[i * 3] * 19595 + rgb[i * 3 + 1] * 38470 + rgb[i * 3 + 2] * 7471 + 0x8000) >> 16);

    // across first, then down, each pass rounded to 8 bits (as Pillow does it)
    const Coefficients across = coefficients(width, out_width), down = coefficients(height, out_height);
    const auto ow = static_cast<std::size_t>(out_width), oh = static_cast<std::size_t>(out_height);
    std::vector<std::uint8_t> wide = grey;
    if (out_width != width) {
        wide.assign(ow * h, 0);
        for (std::size_t y = 0; y < h; y++)
            for (std::size_t xx = 0; xx < ow; xx++) {
                int ss = 1 << (kPrecisionBits - 1);
                for (int x = 0; x < across.count[xx]; x++)
                    ss += grey[y * w + static_cast<std::size_t>(across.first[xx] + x)] *
                          across.weights[xx * static_cast<std::size_t>(across.taps) + static_cast<std::size_t>(x)];
                wide[y * ow + xx] = clip8(ss);
            }
    }
    if (out_height == height) return wide;
    std::vector<std::uint8_t> out(ow * oh);
    for (std::size_t yy = 0; yy < oh; yy++)
        for (std::size_t x = 0; x < ow; x++) {
            int ss = 1 << (kPrecisionBits - 1);
            for (int y = 0; y < down.count[yy]; y++)
                ss += wide[static_cast<std::size_t>(down.first[yy] + y) * ow + x] *
                      down.weights[yy * static_cast<std::size_t>(down.taps) + static_cast<std::size_t>(y)];
            out[yy * ow + x] = clip8(ss);
        }
    return out;
}

PictureHash picture_hash(std::span<const std::uint8_t> rgb, int width, int height) {
    constexpr std::size_t kHash = 16, kSide = kHash * 4;
    PictureHash hash;

    // phash: the picture at 64 x 64, its cosine transform, the lowest 16 x 16 terms against their median
    const std::vector<std::uint8_t> small =
        grey_resized(rgb, width, height, static_cast<int>(kSide), static_cast<int>(kSide));
    std::vector<double> dct(small.begin(), small.end());
    for (std::size_t x = 0; x < kSide; x++) dct2(dct, kSide, kSide, x);     // down each column (axis 0)
    for (std::size_t y = 0; y < kSide; y++) dct2(dct, kSide, 1, y * kSide); // along each row (axis 1)
    std::vector<double> low;
    for (std::size_t y = 0; y < kHash; y++)
        for (std::size_t x = 0; x < kHash; x++) low.push_back(dct[y * kSide + x]);
    std::vector<double> sorted = low;
    std::sort(sorted.begin(), sorted.end());
    const double med = (sorted[sorted.size() / 2 - 1] + sorted[sorted.size() / 2]) / 2;
    std::vector<bool> bits;
    for (const double value : low) bits.push_back(value > med);
    hash.phash = hex_of(bits);

    // dhash: the picture at 17 x 16, each place against the one left of it
    const std::vector<std::uint8_t> strip =
        grey_resized(rgb, width, height, static_cast<int>(kHash + 1), static_cast<int>(kHash));
    bits.clear();
    for (std::size_t y = 0; y < kHash; y++)
        for (std::size_t x = 0; x < kHash; x++)
            bits.push_back(strip[y * (kHash + 1) + x + 1] > strip[y * (kHash + 1) + x]);
    hash.dhash = hex_of(bits);
    return hash;
}

std::pair<double, int> compare_picture_hashes(const std::vector<PictureHash> &seq1,
                                              const std::vector<PictureHash> &seq2) {
    double best = 0;
    int best_offset = 0;
    for (int offset = -5; offset <= 5; offset++) {
        const std::size_t skip1 = offset >= 0 ? static_cast<std::size_t>(offset) : 0,
                          skip2 = offset < 0 ? static_cast<std::size_t>(-offset) : 0;
        if (skip1 > seq1.size() || skip2 > seq2.size()) continue;
        const std::size_t length = std::min(seq1.size() - skip1, seq2.size() - skip2);
        if (length < 10) continue;
        std::vector<double> similarities;
        for (std::size_t i = 0; i < length; i++) {
            const PictureHash &a = seq1[skip1 + i], &b = seq2[skip2 + i];
            const double ph =
                1 - (static_cast<double>(hex_distance(a.phash, b.phash)) / static_cast<double>(a.phash.size() * 4));
            const double dh =
                1 - (static_cast<double>(hex_distance(a.dhash, b.dhash)) / static_cast<double>(a.dhash.size() * 4));
            similarities.push_back((ph + dh) / 2);
        }
        const double average = numpy_mean(similarities);
        if (average > best) {
            best = average;
            best_offset = offset;
        }
    }
    return {best, best_offset};
}

} // namespace rtk::video_renamer
