#include "gpu/correlate.h"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include <torch/torch.h>

#include "base/worker_protocol.h"
#include "gpu/input.h"

namespace rtk::gpu {

namespace {

// pairs x length samples of a file or shared block, on the device
torch::Tensor load(const std::string &path, int64_t pairs, int64_t length, const torch::Device &device) {
    const Input input(path, static_cast<size_t>(pairs * length) * sizeof(float));
    // from_blob does not own the memory: the copy to the device (or the clone) does
    const torch::Tensor mapped = torch::from_blob(const_cast<void *>(input.data()), {pairs, length},
                                                  torch::TensorOptions().dtype(torch::kFloat32));
    return device.is_cuda() ? mapped.to(device) : mapped.clone();
}

// (x - mean) / (std + 1e-9) along each piece; std of the whole piece, not of a sample of it
torch::Tensor normalised(const torch::Tensor &x) {
    const torch::Tensor mean = x.mean(1, /*keepdim=*/true);
    const torch::Tensor spread = x.std(1, /*unbiased=*/false, /*keepdim=*/true);
    return (x - mean) / (spread + 1e-9f);
}

} // namespace

int task_correlate_session() {
    torch::NoGradGuard no_grad;
    const bool gpu = torch::cuda::is_available();
    const torch::Device device = gpu ? torch::Device(torch::kCUDA, 0) : torch::Device(torch::kCPU);
    if (!gpu) rtk::worker::send_log("warning", "torch reports no usable GPU: correlating on the CPU");
    rtk::worker::send_reply({{"ready", true}, {"device", gpu ? "cuda" : "cpu"}});

    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        const nlohmann::json request = nlohmann::json::parse(line);
        const int64_t pairs = request.at("pairs").get<int64_t>(), length = request.at("length").get<int64_t>();
        if (pairs < 1 || length < 2) throw std::runtime_error("correlate: nothing to correlate");

        const torch::Tensor r = normalised(load(request.at("ref").get<std::string>(), pairs, length, device));
        const torch::Tensor t = normalised(load(request.at("tgt").get<std::string>(), pairs, length, device));

        // The transform's size: the next power of two that holds every lag.
        int64_t size = 1;
        while (size < 2 * length - 1) size *= 2;
        const torch::Tensor spectrum = torch::fft::rfft(r, size, 1) * torch::conj(torch::fft::rfft(t, size, 1));
        const torch::Tensor circular = torch::fft::irfft(spectrum, size, 1);
        // lag m >= 0 is at index m, lag m < 0 at index size + m: laid out from -(L-1) to L-1
        const torch::Tensor full =
            torch::cat({circular.narrow(1, size - (length - 1), length - 1), circular.narrow(1, 0, length)}, 1);

        const torch::Tensor magnitude = full.abs();
        const torch::Tensor k = magnitude.argmax(1);
        const torch::Tensor peak = magnitude.gather(1, k.unsqueeze(1)).squeeze(1);
        const torch::Tensor energy = torch::sqrt((r * r).sum(1) * (t * t).sum(1)) + 1e-9f;
        const torch::Tensor score = (peak / energy).to(torch::kCPU);
        const torch::Tensor lag = (k - (length - 1)).to(torch::kCPU);

        std::vector<double> scores;
        std::vector<int64_t> lags;
        for (int64_t i = 0; i < pairs; i++) {
            // the score as the 32-bit float it is; a double holds it exactly
            scores.push_back(static_cast<double>(score[i].item<float>()));
            lags.push_back(lag[i].item<int64_t>());
        }
        rtk::worker::send_reply({{"scores", scores}, {"lags", lags}});
    }
    rtk::worker::send_result({{"device", gpu ? "cuda" : "cpu"}});
    return 0;
}

} // namespace rtk::gpu
