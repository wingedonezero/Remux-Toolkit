// rtk-gpu: the GPU worker. The only program that links torch: the app starts
// and works without torch installed, and when a task ends the worker exits,
// which frees the GPU memory. As Video-Sync-GUI's vsg-gpu, with this app's
// tasks.
//
//   rtk-gpu info                is there a usable GPU, and does torch work on it
//   rtk-gpu correlate-session   the renamer's Correlation mode (gpu/correlate.h)
//
// What it says is one JSON object a line on standard output
// (base/worker_protocol.h).

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

#include <torch/torch.h>

#include "base/worker_protocol.h"
#include "gpu/correlate.h"

namespace {

void prepare_gpu_environment() {
    // On a machine with a discrete card and an integrated one, torch must
    // never start on the integrated one (it crashes on the first kernel).
    // The app passes the device; this default is the fallback when the
    // worker is run by hand. An explicit value always wins.
    ::setenv("HIP_VISIBLE_DEVICES", "0", /*overwrite=*/0);
}

int task_info() {
    const char *visible = std::getenv("HIP_VISIBLE_DEVICES");
    nlohmann::json result = {{"torch_version", RTK_TORCH_VERSION},
                             {"available", false},
                             {"device_count", 0},
                             {"visible_devices", visible ? visible : ""},
                             {"self_check_error", 0.0}};
    if (!torch::cuda::is_available()) {
        rtk::worker::send_log("warning", "torch reports no usable GPU");
        rtk::worker::send_result(result);
        return 0;
    }
    result["available"] = true;
    result["device_count"] = static_cast<int>(torch::cuda::device_count());

    // A real-to-complex transform and back must return the signal it was given.
    torch::NoGradGuard no_grad;
    const torch::Device device(torch::kCUDA, 0);
    const int64_t n = 1 << 16;
    const torch::Tensor signal = torch::sin(torch::arange(n, torch::kFloat32) * 0.01f).to(device);
    const torch::Tensor back = torch::fft::irfft(torch::fft::rfft(signal), n);
    result["self_check_error"] = (back - signal).abs().max().item<double>();
    rtk::worker::send_result(result);
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    prepare_gpu_environment();
    if (argc < 2) {
        rtk::worker::send_error("no task given");
        return 2;
    }
    try {
        if (std::strcmp(argv[1], "info") == 0) return task_info();
        if (std::strcmp(argv[1], "correlate-session") == 0) return rtk::gpu::task_correlate_session();
        rtk::worker::send_error(std::string("unknown task ") + argv[1]);
        return 2;
    } catch (const std::exception &e) {
        // torch reports its failures as exceptions; the app gets the text
        rtk::worker::send_error(e.what());
        return 1;
    }
}
