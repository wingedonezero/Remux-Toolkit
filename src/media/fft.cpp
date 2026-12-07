#include "media/fft.h"

#include <cmath>
#include <cstring>
#include <numbers>
#include <stdexcept>
#include <vector>

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/tx.h>
}

namespace rtk::media {

namespace {
constexpr std::size_t kLargest = std::size_t{1} << 17; // what av_tx is asked for at most
}

struct RealFft::State {
    // a larger one: the even and the odd samples by a transform of half the size
    std::unique_ptr<RealFft> half;
    std::vector<double> samples;
    std::vector<std::complex<double>> even, odd, turn;

    AVTXContext *context = nullptr;
    av_tx_fn transform = nullptr;
    double *input = nullptr;           // the transform may write over its input: ours is a copy
    AVComplexDouble *output = nullptr; // size / 2 + 1
};

RealFft::RealFft(std::size_t size) : state_(std::make_unique<State>()), size_(size) {
    if (size > kLargest) {
        state_->half = std::make_unique<RealFft>(size / 2);
        state_->samples.resize(size / 2);
        state_->even.resize(size / 4 + 1);
        state_->odd.resize(size / 4 + 1);
        for (std::size_t k = 0; k <= size / 4; k++)
            state_->turn.push_back(
                std::polar(1.0, -2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(size)));
        return;
    }
    const double scale = 1.0;
    if (av_tx_init(&state_->context, &state_->transform, AV_TX_DOUBLE_RDFT, 0, static_cast<int>(size), &scale, 0) < 0)
        throw std::runtime_error("the Fourier transform could not be set up");
    state_->input = static_cast<double *>(av_malloc(sizeof(double) * size));
    state_->output = static_cast<AVComplexDouble *>(av_malloc(sizeof(AVComplexDouble) * (size / 2 + 1)));
    if (!state_->input || !state_->output) throw std::bad_alloc();
}

RealFft::~RealFft() {
    av_tx_uninit(&state_->context);
    av_free(state_->input);
    av_free(state_->output);
}

void RealFft::forward(std::span<const double> in, std::span<std::complex<double>> out) {
    if (state_->half) {
        const std::size_t n = size_ / 2;
        for (const bool odd : {false, true}) {
            for (std::size_t i = 0; i < n; i++) state_->samples[i] = in[2 * i + (odd ? 1 : 0)];
            state_->half->forward(state_->samples, odd ? state_->odd : state_->even);
        }
        // at k the even half's plus the odd half's turned by k; at n - k both mirrored
        for (std::size_t k = 0; k <= n / 2; k++) {
            const std::complex<double> turned = state_->odd[k] * state_->turn[k];
            out[k] = state_->even[k] + turned;
            out[n - k] = std::conj(state_->even[k] - turned);
        }
        return;
    }
    std::memcpy(state_->input, in.data(), sizeof(double) * size_);
    state_->transform(state_->context, state_->output, state_->input, sizeof(double));
    for (std::size_t i = 0; i <= size_ / 2; i++) out[i] = {state_->output[i].re, state_->output[i].im};
}

} // namespace rtk::media
