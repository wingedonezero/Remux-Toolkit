// The sums the audio comparison is made of, as scipy, numpy and librosa give
// them: filters, the spectrum over time, the delay between two sounds, the
// true peak, the pitch. Every one works on a sound it is handed as samples,
// piece by piece where the sound is long (a movie's track is mapped from
// disk, not held in memory).

#ifndef RTK_TOOLS_AUDIO_COMPARISON_DSP_H
#define RTK_TOOLS_AUDIO_COMPARISON_DSP_H

#include <array>
#include <atomic>
#include <complex>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rtk::audio_comparison_analysis {

// Samples of one channel: they may lie apart (the channels of a decoded file follow one another sample by sample).
struct Channel {
    const float *data = nullptr;
    std::size_t stride = 1, size = 0;
    float operator[](std::size_t i) const { return data[i * stride]; }
    Channel from(std::size_t first, std::size_t count) const { return {data + first * stride, stride, count}; }
};
inline Channel channel_of(std::span<const float> samples) {
    return {samples.data(), 1, samples.size()};
}

// ---- filters ----

// scipy.signal.butter(4, [low, high], "bandpass", output="sos"), the edges as shares of half the sample rate.
struct Section {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
};
std::vector<Section> butter_bandpass(int order, double low, double high);
// scipy.signal.sosfilt from rest: the sum of the squares of what comes out, and that itself when `out` is given.
double filter(const std::vector<Section> &sections, Channel in, std::vector<float> *out = nullptr);

// ---- the spectrum over time ----

// |librosa.stft(y, n_fft, hop_length)|: each frame's bins handed over in turn.
std::size_t stft_frames(std::size_t samples, std::size_t n_fft, std::size_t hop);
void each_stft_frame(Channel y, std::size_t n_fft, std::size_t hop,
                     const std::function<void(std::size_t frame, std::span<const float> magnitude)> &each,
                     const std::atomic<bool> *cancel = nullptr);

// librosa.filters.mel(sr, n_fft, n_mels): for each mel bin its first FFT bin with a weight, and the weights.
struct MelBin {
    std::size_t first = 0;
    std::vector<float> weights;
};
std::vector<MelBin> mel_filters(double sr, std::size_t n_fft, std::size_t n_mels);
double hz_to_mel(double hz);
double mel_to_hz(double mel);

// librosa.amplitude_to_db(magnitude, ref=np.max): nothing more than 80 dB under the loudest
std::vector<float> amplitude_to_db(std::span<const float> magnitude);

// ---- how late one sound is against another ----

struct Delay {
    double offset_s = 0;   // how much later the candidate is
    double confidence = 0; // the correlation's peak over its mean size
};
// Pieces of 5 seconds, one every 2.5, each correlated with the piece at the same time of the other.
struct Alignment {
    std::vector<double> times_s;
    std::vector<Delay> pieces;
};
Alignment align_pieces(std::span<const float> ref, std::span<const float> cand, int sr,
                       const std::atomic<bool> *cancel = nullptr);

// ---- the rest ----

// The largest sample of the sound brought to four times its rate (scipy.signal.resample_poly(y, 4, 1)).
double true_peak(Channel y);

// librosa.yin(y, fmin=80, fmax=400, sr, frame_length=2048, hop_length=512): the middle of the pitches found.
std::optional<double> median_pitch(Channel y, int sr);

// numpy.percentile(values, q) and numpy.median(values)
double percentile(std::vector<double> values, double q);
double median(std::vector<double> values);

// soxr.resample(y, from, to, quality="HQ"), one channel
std::vector<float> resample(Channel y, double from, double to);

} // namespace rtk::audio_comparison_analysis

#endif
