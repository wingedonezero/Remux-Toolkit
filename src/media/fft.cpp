#include "media/fft.h"

#include <cstring>
#include <stdexcept>

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/tx.h>
}

namespace rtk::media {

struct RealFft::State {
    AVTXContext *context = nullptr;
    av_tx_fn transform = nullptr;
    double *input = nullptr;           // the transform may write over its input: ours is a copy
    AVComplexDouble *output = nullptr; // size / 2 + 1
};

RealFft::RealFft(std::size_t size) : state_(std::make_unique<State>()), size_(size) {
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
    std::memcpy(state_->input, in.data(), sizeof(double) * size_);
    state_->transform(state_->context, state_->output, state_->input, sizeof(double));
    for (std::size_t i = 0; i <= size_ / 2; i++) out[i] = {state_->output[i].re, state_->output[i].im};
}

} // namespace rtk::media
