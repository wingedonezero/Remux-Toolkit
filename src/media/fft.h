// A real-to-complex Fourier transform in double precision, by FFmpeg's own
// (libavutil's av_tx). For spectrograms (the renamer's peak and MFCC modes,
// Audio Comparison Analysis) and for laying one long sound over another.
//
// av_tx has fast transforms up to a size, and for a larger one quietly takes
// the plain sum, which is thousands of times slower: a larger one is made
// here of two of half its size, as often as it takes.
//
// With src/media/chromaprint.cpp's library, the only use of FFmpeg's
// libraries in our code; this file's .cpp is the only one of ours that
// includes an FFmpeg header.

#ifndef RTK_MEDIA_FFT_H
#define RTK_MEDIA_FFT_H

#include <complex>
#include <cstddef>
#include <memory>
#include <span>

namespace rtk::media {

class RealFft {
  public:
    // A transform of `size` samples (a power of two).
    explicit RealFft(std::size_t size);
    ~RealFft();
    RealFft(const RealFft &) = delete;
    RealFft &operator=(const RealFft &) = delete;

    std::size_t size() const { return size_; }
    // out: size / 2 + 1 values, the transform's first half (the rest mirrors it). in: size samples.
    void forward(std::span<const double> in, std::span<std::complex<double>> out);

  private:
    struct State;
    std::unique_ptr<State> state_;
    std::size_t size_;
};

} // namespace rtk::media

#endif
