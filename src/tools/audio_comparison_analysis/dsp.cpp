#include "tools/audio_comparison_analysis/dsp.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <thread>

#include "media/fft.h"
#include "media/resample.h"

namespace rtk::audio_comparison_analysis {

// ---- filters ----

std::vector<Section> butter_bandpass(int order, double low, double high) {
    using Complex = std::complex<double>;
    // the edges bent so that they are right after the bilinear transform (scipy's fs = 2)
    const double fs = 2.0;
    const double w1 = 2 * fs * std::tan(std::numbers::pi * low / fs),
                 w2 = 2 * fs * std::tan(std::numbers::pi * high / fs);
    const double bw = w2 - w1, w0 = std::sqrt(w1 * w2);
    const double fs2 = 2 * fs;
    std::vector<Section> sections;
    // Each pole of the low-pass prototype above the real axis gives two of the
    // band-pass, each with its mirror image: two sections. (The order is even.)
    Complex gain = 1.0;
    for (int m = -order + 1; m < 0; m += 2) {
        const Complex p = -std::exp(Complex(0, std::numbers::pi * m / (2.0 * order)));
        const Complex scaled = p * (bw / 2), root = std::sqrt(scaled * scaled - w0 * w0);
        for (const Complex analog : {scaled + root, scaled - root}) {
            const Complex digital = (fs2 + analog) / (fs2 - analog);
            // two zeros a section, at 1 and at -1
            sections.push_back({1.0, 0.0, -1.0, -2.0 * digital.real(), std::norm(digital)});
            // of the pole and its mirror image: fs2 (one zero at the origin) over |fs2 - pole| squared
            gain *= fs2 / std::norm(fs2 - analog) * bw;
        }
    }
    // the prototype has `order` poles: bw to that power, shared out over as many sections
    const double g = std::pow(std::abs(gain), 1.0 / static_cast<double>(sections.size()));
    for (Section &s : sections) {
        s.b0 *= g;
        s.b2 *= g;
    }
    return sections;
}

double filter(const std::vector<Section> &sections, Channel in, std::vector<float> *out) {
    std::vector<std::array<double, 2>> state(sections.size(), {0.0, 0.0});
    if (out) out->resize(in.size);
    double squares = 0;
    for (std::size_t i = 0; i < in.size; i++) {
        double x = static_cast<double>(in[i]);
        for (std::size_t s = 0; s < sections.size(); s++) {
            const Section &c = sections[s];
            const double y = c.b0 * x + state[s][0];
            state[s][0] = c.b1 * x - c.a1 * y + state[s][1];
            state[s][1] = c.b2 * x - c.a2 * y;
            x = y;
        }
        if (out) (*out)[i] = static_cast<float>(x);
        squares += x * x;
    }
    return squares;
}

// ---- the spectrum over time ----

std::size_t stft_frames(std::size_t samples, std::size_t n_fft, std::size_t hop) {
    const std::size_t padded = samples + 2 * (n_fft / 2);
    return padded < n_fft ? 0 : 1 + (padded - n_fft) / hop;
}

void each_stft_frame(Channel y, std::size_t n_fft, std::size_t hop,
                     const std::function<void(std::size_t, std::span<const float>)> &each,
                     const std::atomic<bool> *cancel) {
    const std::size_t bins = n_fft / 2 + 1, frames = stft_frames(y.size, n_fft, hop);
    std::vector<double> window(n_fft), samples(n_fft);
    for (std::size_t n = 0; n < n_fft; n++)
        window[n] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(n) / static_cast<double>(n_fft));
    media::RealFft fft(n_fft);
    std::vector<std::complex<double>> out(bins);
    std::vector<float> magnitude(bins);
    const auto pad = static_cast<std::ptrdiff_t>(n_fft / 2), size = static_cast<std::ptrdiff_t>(y.size);
    for (std::size_t t = 0; t < frames; t++) {
        if (cancel && t % 256 == 0 && cancel->load()) return;
        const std::ptrdiff_t start = static_cast<std::ptrdiff_t>(t * hop) - pad;
        for (std::size_t n = 0; n < n_fft; n++) {
            const std::ptrdiff_t i = start + static_cast<std::ptrdiff_t>(n);
            samples[n] = i >= 0 && i < size ? window[n] * static_cast<double>(y[static_cast<std::size_t>(i)]) : 0.0;
        }
        fft.forward(samples, out);
        for (std::size_t f = 0; f < bins; f++) magnitude[f] = static_cast<float>(std::sqrt(std::norm(out[f])));
        each(t, magnitude);
    }
}

double hz_to_mel(double hz) {
    const double f_sp = 200.0 / 3, min_log_mel = 1000.0 / f_sp, logstep = std::log(6.4) / 27.0;
    return hz >= 1000.0 ? min_log_mel + std::log(hz / 1000.0) / logstep : hz / f_sp;
}
double mel_to_hz(double mel) {
    const double f_sp = 200.0 / 3, min_log_mel = 1000.0 / f_sp, logstep = std::log(6.4) / 27.0;
    return mel >= min_log_mel ? 1000.0 * std::exp(logstep * (mel - min_log_mel)) : f_sp * mel;
}

std::vector<MelBin> mel_filters(double sr, std::size_t n_fft, std::size_t n_mels) {
    const std::size_t bins = n_fft / 2 + 1;
    std::vector<double> edges(n_mels + 2);
    const double top = hz_to_mel(sr / 2);
    for (std::size_t i = 0; i < edges.size(); i++)
        edges[i] = mel_to_hz(top * static_cast<double>(i) / static_cast<double>(n_mels + 1));
    std::vector<MelBin> mels(n_mels);
    for (std::size_t m = 0; m < n_mels; m++) {
        const double scale = 2.0 / (edges[m + 2] - edges[m]);
        for (std::size_t f = 0; f < bins; f++) {
            const double hz = static_cast<double>(f) * sr / static_cast<double>(n_fft);
            const double rise = (hz - edges[m]) / (edges[m + 1] - edges[m]),
                         fall = (edges[m + 2] - hz) / (edges[m + 2] - edges[m + 1]);
            const double weight = std::min(rise, fall);
            if (weight <= 0) {
                if (!mels[m].weights.empty()) break;
                continue;
            }
            if (mels[m].weights.empty()) mels[m].first = f;
            mels[m].weights.push_back(static_cast<float>(weight * scale));
        }
    }
    return mels;
}

std::vector<float> amplitude_to_db(std::span<const float> magnitude) {
    constexpr float kLeast = 1e-10f; // of the square
    float loudest = 0;
    for (const float m : magnitude) loudest = std::max(loudest, m);
    const float ref = 10.0f * std::log10(std::max(kLeast, loudest * loudest));
    std::vector<float> db(magnitude.size());
    float top = -std::numeric_limits<float>::infinity();
    for (std::size_t i = 0; i < db.size(); i++) {
        db[i] = 10.0f * std::log10(std::max(kLeast, magnitude[i] * magnitude[i])) - ref;
        top = std::max(top, db[i]);
    }
    for (float &value : db) value = std::max(value, top - 80.0f);
    return db;
}

// ---- how late one sound is against another ----

Alignment align_pieces(std::span<const float> ref, std::span<const float> cand, int sr,
                       const std::atomic<bool> *cancel) {
    Alignment found;
    const std::size_t shorter = std::min(ref.size(), cand.size());
    if (shorter == 0 || sr <= 0) return found;
    const std::size_t piece = 5 * static_cast<std::size_t>(sr), hop = piece / 2;
    const std::size_t last = shorter > piece ? shorter - piece : 0;
    std::vector<std::size_t> starts;
    for (std::size_t start = 0; start <= last; start += hop) starts.push_back(start);
    found.pieces.resize(starts.size());
    for (const std::size_t start : starts) found.times_s.push_back(static_cast<double>(start) / sr);

    // A correlation by way of the spectrum: the candidate's, times the
    // reference's turned round. The transform back is one forward (its input
    // is the conjugate, its output real): the real parts of a transform of the
    // whole, mirrored spectrum, worked as two real transforms.
    const auto work = [&](std::size_t from, std::size_t step) {
        std::size_t n = 1;
        while (n < 2 * piece) n *= 2;
        media::RealFft fft(n);
        std::vector<double> a(n), b(n), c(n);
        std::vector<std::complex<double>> fa(n / 2 + 1), fb(n / 2 + 1), fc(n / 2 + 1), fd(n / 2 + 1);
        for (std::size_t p = from; p < starts.size(); p += step) {
            if (cancel && cancel->load()) return;
            const std::size_t start = starts[p], count_r = std::min(piece, ref.size() - start),
                              count_c = std::min(piece, cand.size() - start);
            std::fill(a.begin(), a.end(), 0.0);
            std::fill(b.begin(), b.end(), 0.0);
            for (std::size_t i = 0; i < count_r; i++) a[i] = static_cast<double>(ref[start + i]);
            for (std::size_t i = 0; i < count_c; i++) b[i] = static_cast<double>(cand[start + i]);
            fft.forward(a, fa);
            fft.forward(b, fb);
            // x[k] = cand^[k] * conj(ref^[k]); its inverse transform is the correlation at each lag, round the end
            for (std::size_t k = 0; k <= n / 2; k++) fa[k] = fb[k] * std::conj(fa[k]);
            // Of a real signal's spectrum X, the signal at t is the transform of
            // (Re X + Im X), taken over the whole circle, real part plus
            // imaginary part, by n (Hartley).
            for (std::size_t k = 0; k < n; k++) {
                const std::complex<double> x = k <= n / 2 ? fa[k] : std::conj(fa[n - k]);
                c[k] = x.real() - x.imag();
            }
            fft.forward(c, fc);
            const auto at = [&](std::size_t t) { // the correlation at lag t (from n / 2 on: t - n)
                const std::complex<double> y = t <= n / 2 ? fc[t] : std::conj(fc[n - t]);
                return (y.real() - y.imag()) / static_cast<double>(n);
            };
            // in the order numpy has them: from the candidate earliest to latest
            double best = -std::numeric_limits<double>::infinity(), size = 0;
            std::ptrdiff_t best_lag = 0;
            const auto first = -static_cast<std::ptrdiff_t>(count_r) + 1, end = static_cast<std::ptrdiff_t>(count_c);
            for (std::ptrdiff_t lag = first; lag < end; lag++) {
                const double value = at(static_cast<std::size_t>(lag < 0 ? lag + static_cast<std::ptrdiff_t>(n) : lag));
                size += std::fabs(value);
                if (value > best) {
                    best = value;
                    best_lag = lag;
                }
            }
            found.pieces[p] = {static_cast<double>(best_lag) / sr,
                               best / (size / static_cast<double>(end - first) + 1e-12)};
        }
    };
    const std::size_t workers = std::clamp<std::size_t>(std::thread::hardware_concurrency() / 4, 1, 6);
    std::vector<std::thread> threads;
    for (std::size_t w = 0; w < workers; w++) threads.emplace_back(work, w, workers);
    for (std::thread &t : threads) t.join();
    return found;
}

// ---- the rest ----

double true_peak(Channel y) {
    constexpr std::size_t kUp = 4, kHalf = 10 * kUp;
    // scipy.signal.firwin(81, 1 / 4, window=("kaiser", 5.0)) times 4
    static const std::array<float, 2 * kHalf + 1> taps = [] {
        const auto bessel = [](double x) { // I0
            double sum = 1, term = 1;
            for (int k = 1; k < 60; k++) {
                term *= (x / (2 * k)) * (x / (2 * k));
                sum += term;
            }
            return sum;
        };
        std::array<double, 2 * kHalf + 1> h{};
        double total = 0;
        for (std::size_t n = 0; n < h.size(); n++) {
            const double i = static_cast<double>(n) - static_cast<double>(kHalf);
            const double x = i / kUp, r = i / kHalf;
            const double sinc = n == kHalf ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
            h[n] = sinc / kUp * bessel(5.0 * std::sqrt(1 - r * r)) / bessel(5.0);
            total += h[n];
        }
        std::array<float, 2 * kHalf + 1> out{};
        for (std::size_t i = 0; i < h.size(); i++) out[i] = static_cast<float>(h[i] / total * kUp);
        return out;
    }();
    // Of the output's samples, four to each of the input's, each is the input around it times every fourth tap. Worked
    // a block at a time and tap by tap, which the compiler makes wide sums of.
    constexpr std::size_t kReach = kHalf / kUp, kBlock = 4096; // 10 samples either side
    std::vector<float> near(kBlock + 2 * kReach), sum(kBlock);
    float peak = 0;
    for (std::size_t first = 0; first < y.size; first += kBlock) {
        const std::size_t count = std::min(kBlock, y.size - first);
        for (std::size_t i = 0; i < count + 2 * kReach; i++) {
            const std::size_t at = first + i; // of the sound, and kReach further on
            near[i] = at >= kReach && at - kReach < y.size ? y[at - kReach] : 0.0f;
        }
        for (std::size_t phase = 0; phase < kUp; phase++) {
            std::fill(sum.begin(), sum.end(), 0.0f);
            for (std::size_t j = 0; j <= 2 * kReach; j++) {
                // the sample j - kReach away, and the tap that far from the middle
                const std::size_t tap = phase + 2 * kHalf - kUp * j;
                if (tap > 2 * kHalf) continue;
                const float weight = taps[tap];
                for (std::size_t i = 0; i < count; i++) sum[i] += near[i + j] * weight;
            }
            for (std::size_t i = 0; i < count; i++) peak = std::max(peak, std::fabs(sum[i]));
        }
    }
    return static_cast<double>(peak);
}

std::optional<double> median_pitch(Channel y, int sr) {
    constexpr std::size_t kFrame = 2048, kHop = 512;
    if (y.size == 0) return std::nullopt;
    const auto min_period = static_cast<std::size_t>(std::floor(sr / 400.0));
    const std::size_t max_period = std::min(static_cast<std::size_t>(std::ceil(sr / 80.0)), kFrame - 1);
    if (min_period < 1 || max_period <= min_period + 1) return std::nullopt;
    const std::size_t frames = 1 + y.size / kHop;
    const auto size = static_cast<std::ptrdiff_t>(y.size);
    media::RealFft fft(2 * kFrame);
    std::vector<double> in(2 * kFrame), power(2 * kFrame), frame(kFrame), d(max_period + 1), acf(max_period + 1),
        norm(max_period - min_period + 1);
    std::vector<std::complex<double>> out(kFrame + 1);
    std::vector<double> pitches;
    for (std::size_t t = 0; t < frames; t++) {
        const std::ptrdiff_t start = static_cast<std::ptrdiff_t>(t * kHop) - static_cast<std::ptrdiff_t>(kFrame / 2);
        for (std::size_t n = 0; n < kFrame; n++) {
            const std::ptrdiff_t i = start + static_cast<std::ptrdiff_t>(n);
            frame[n] = i >= 0 && i < size ? static_cast<double>(y[static_cast<std::size_t>(i)]) : 0.0;
        }
        // the frame's correlation with itself, by way of its power spectrum (which is even: its transform is real)
        std::copy(frame.begin(), frame.end(), in.begin());
        std::fill(in.begin() + static_cast<std::ptrdiff_t>(kFrame), in.end(), 0.0);
        fft.forward(in, out);
        for (std::size_t k = 0; k < power.size(); k++) power[k] = std::norm(out[k <= kFrame ? k : 2 * kFrame - k]);
        fft.forward(power, out);
        for (std::size_t k = 0; k <= max_period; k++) acf[k] = out[k].real() / static_cast<double>(2 * kFrame);
        // the difference function, and over its own running mean
        double energy = 0, sum = 0;
        for (std::size_t k = 1; k <= max_period; k++) {
            energy += frame[k - 1] * frame[k - 1];
            d[k] = 2 * (acf[0] - acf[k]) - energy;
            sum += d[k];
            if (k >= min_period)
                norm[k - min_period] =
                    d[k] / (sum / static_cast<double>(k) + static_cast<double>(std::numeric_limits<float>::min()));
        }
        // the first dip under 0.1, or else the lowest place
        const std::size_t n = norm.size();
        std::size_t best = 0;
        bool found = false;
        for (std::size_t i = 0; i < n && !found; i++) {
            const bool dip =
                i == 0 ? norm[0] < norm[1] : norm[i] < norm[i - 1] && (i + 1 == n || norm[i] <= norm[i + 1]);
            if (dip && norm[i] < 0.1) {
                best = i;
                found = true;
            }
        }
        if (!found) best = static_cast<std::size_t>(std::min_element(norm.begin(), norm.end()) - norm.begin());
        double shift = 0;
        if (best > 0 && best + 1 < n) {
            const double a = norm[best + 1] + norm[best - 1] - 2 * norm[best],
                         b = (norm[best + 1] - norm[best - 1]) / 2;
            if (std::fabs(b) < std::fabs(a)) shift = -b / a;
        }
        const double pitch = sr / (static_cast<double>(min_period + best) + shift);
        if (std::isfinite(pitch)) pitches.push_back(pitch);
    }
    if (pitches.empty()) return std::nullopt;
    return median(std::move(pitches));
}

double percentile(std::vector<double> values, double q) {
    if (values.empty()) return std::numeric_limits<double>::quiet_NaN();
    std::sort(values.begin(), values.end());
    const double at = static_cast<double>(values.size() - 1) * q / 100.0;
    const auto low = static_cast<std::size_t>(std::floor(at));
    const std::size_t high = std::min(low + 1, values.size() - 1);
    return values[low] + (values[high] - values[low]) * (at - static_cast<double>(low));
}

double median(std::vector<double> values) {
    if (values.empty()) return std::numeric_limits<double>::quiet_NaN();
    std::sort(values.begin(), values.end());
    const std::size_t mid = values.size() / 2;
    return values.size() % 2 ? values[mid] : (values[mid - 1] + values[mid]) / 2;
}

std::vector<float> resample(Channel y, double from, double to) {
    std::vector<float> in(y.size);
    for (std::size_t i = 0; i < y.size; i++) in[i] = y[i];
    return media::resample_hq(in, from, to);
}

} // namespace rtk::audio_comparison_analysis
