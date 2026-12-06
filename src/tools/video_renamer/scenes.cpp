#include "tools/video_renamer/scenes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "base/pytext.h"

namespace rtk::video_renamer {

namespace {

// OpenCV's cvRound: to the nearest whole number, a half to the even one
int cv_round(double value) {
    return static_cast<int>(std::nearbyint(value));
}

constexpr int kCoefBits = 11, kCoefScale = 1 << kCoefBits;

// Where each output place reads from along one direction, and with what
// weights (OpenCV's resize, INTER_LINEAR): the place before, the place
// after, and the after's share as a whole number of 2048ths.
struct Taps {
    std::vector<int> index;
    std::vector<std::array<int, 2>> weight;
};
Taps taps(int in_size, int out_size) {
    Taps t;
    const double scale = static_cast<double>(in_size) / out_size;
    for (int d = 0; d < out_size; d++) {
        auto f = static_cast<float>((d + 0.5) * scale - 0.5);
        int s = static_cast<int>(std::floor(f));
        f -= static_cast<float>(s);
        if (s < 0) {
            f = 0;
            s = 0;
        }
        if (s >= in_size - 1) {
            f = 0;
            s = in_size - 1;
        }
        const auto as_short = [](float v) { return std::clamp(cv_round(static_cast<double>(v)), -32768, 32767); };
        t.index.push_back(s);
        t.weight.push_back({as_short((1.0f - f) * kCoefScale), as_short(f * kCoefScale)});
    }
    return t;
}

} // namespace

std::vector<std::uint8_t> cv_resize_linear(std::span<const std::uint8_t> bgr, int width, int height, int out_width,
                                           int out_height) {
    const Taps across = taps(width, out_width), down = taps(height, out_height);
    const auto w = static_cast<std::size_t>(width), ow = static_cast<std::size_t>(out_width),
               oh = static_cast<std::size_t>(out_height);
    std::vector<std::uint8_t> out(ow * oh * 3);
    // a source row brought to the output's width, its values 2048 times too large
    const auto row = [&](int sy, std::vector<int> &into) {
        const std::uint8_t *src = bgr.data() + static_cast<std::size_t>(sy) * w * 3;
        for (std::size_t dx = 0; dx < ow; dx++) {
            const auto sx = static_cast<std::size_t>(across.index[dx]);
            const std::size_t next = sx + 1 < w ? sx + 1 : sx;
            for (std::size_t c = 0; c < 3; c++)
                into[dx * 3 + c] = src[sx * 3 + c] * across.weight[dx][0] + src[next * 3 + c] * across.weight[dx][1];
        }
    };
    std::vector<int> upper(ow * 3), lower(ow * 3);
    int have_upper = -1, have_lower = -1;
    for (std::size_t dy = 0; dy < oh; dy++) {
        const int sy = down.index[dy], sy1 = std::min(sy + 1, height - 1);
        if (have_lower == sy) {
            upper.swap(lower);
            std::swap(have_upper, have_lower);
        }
        if (have_upper != sy) {
            row(sy, upper);
            have_upper = sy;
        }
        if (have_lower != sy1) {
            row(sy1, lower);
            have_lower = sy1;
        }
        const int b0 = down.weight[dy][0], b1 = down.weight[dy][1];
        for (std::size_t i = 0; i < ow * 3; i++)
            out[dy * ow * 3 + i] =
                static_cast<std::uint8_t>((((b0 * (upper[i] >> 4)) >> 16) + ((b1 * (lower[i] >> 4)) >> 16) + 2) >> 2);
    }
    return out;
}

std::vector<std::uint8_t> cv_bgr_to_hsv(std::span<const std::uint8_t> bgr) {
    constexpr int kShift = 12;
    static const auto tables = [] {
        std::array<std::array<int, 256>, 2> t{};
        for (int i = 1; i < 256; i++) {
            t[0][static_cast<std::size_t>(i)] = cv_round((255 << kShift) / (1.0 * i));
            t[1][static_cast<std::size_t>(i)] = cv_round((180 << kShift) / (6.0 * i));
        }
        return t;
    }();
    std::vector<std::uint8_t> out(bgr.size());
    for (std::size_t i = 0; i + 2 < bgr.size(); i += 3) {
        const int b = bgr[i], g = bgr[i + 1], r = bgr[i + 2];
        const int v = std::max({b, g, r}), vmin = std::min({b, g, r});
        const int diff = v - vmin;
        const int vr = v == r ? -1 : 0, vg = v == g ? -1 : 0;
        const int s = (diff * tables[0][static_cast<std::size_t>(v)] + (1 << (kShift - 1))) >> kShift;
        int h = (vr & (g - b)) + (~vr & ((vg & (b - r + 2 * diff)) + ((~vg) & (r - g + 4 * diff))));
        h = (h * tables[1][static_cast<std::size_t>(diff)] + (1 << (kShift - 1))) >> kShift;
        if (h < 0) h += 180;
        out[i] = static_cast<std::uint8_t>(std::clamp(h, 0, 255));
        out[i + 1] = static_cast<std::uint8_t>(s);
        out[i + 2] = static_cast<std::uint8_t>(v);
    }
    return out;
}

SceneDetector::SceneDetector(int width, int height, double threshold, int min_scene_frames)
    : width_(width), height_(height), small_width_(width), small_height_(height), threshold_(threshold),
      min_frames_(static_cast<std::size_t>(std::max(min_scene_frames, 0))) {
    // PySceneDetect works at about 256 across the longer side
    const int longer = std::max(width, height);
    if (longer >= 256) {
        const double factor = longer / 256.0;
        if (factor > 1.0) {
            small_width_ = std::max(1, static_cast<int>(py::round_half_even(width / factor)));
            small_height_ = std::max(1, static_cast<int>(py::round_half_even(height / factor)));
        }
    }
}

void SceneDetector::feed(std::span<const std::uint8_t> bgr) {
    const bool resize = small_width_ != width_ || small_height_ != height_;
    const std::vector<std::uint8_t> hsv =
        resize ? cv_bgr_to_hsv(cv_resize_linear(bgr, width_, height_, small_width_, small_height_))
               : cv_bgr_to_hsv(bgr);
    const std::size_t frame = frames_++;
    double score = 0.0;
    if (!previous_.empty()) {
        std::array<std::uint64_t, 3> sums{};
        for (std::size_t i = 0; i < hsv.size(); i++)
            sums[i % 3] +=
                static_cast<std::uint64_t>(std::abs(static_cast<int>(hsv[i]) - static_cast<int>(previous_[i])));
        const double pixels = static_cast<double>(small_width_) * static_cast<double>(small_height_);
        // hue, saturation and brightness count the same; edges not at all
        score = (((0.0 + static_cast<double>(sums[0]) / pixels * 1.0) + static_cast<double>(sums[1]) / pixels * 1.0) +
                 static_cast<double>(sums[2]) / pixels * 1.0 + 0.0 * 0.0) /
                3.0;
    }
    previous_ = hsv;
    last_score_ = score;
    const bool above = score >= threshold_;

    // PySceneDetect's flash filter (merge mode): cuts closer together than the shortest scene become one
    if (min_frames_ == 0) {
        if (above) cuts_.push_back(frame);
        return;
    }
    if (!last_above_) last_above_ = frame;
    const bool min_length_met = frame - *last_above_ >= min_frames_;
    if (above) last_above_ = frame;
    if (merge_triggered_) {
        if (min_length_met && !above && *last_above_ - merge_start_ >= min_frames_) {
            merge_triggered_ = false;
            cuts_.push_back(*last_above_);
        }
        return;
    }
    if (!above) return;
    if (min_length_met) {
        merge_enabled_ = true;
        cuts_.push_back(frame);
        return;
    }
    if (merge_enabled_) {
        merge_triggered_ = true;
        merge_start_ = frame;
    }
}

std::vector<double> SceneDetector::scene_durations(std::int64_t fps_num, std::int64_t fps_den) const {
    std::vector<std::size_t> cuts = cuts_;
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    if (cuts.empty() || frames_ == 0 || fps_num <= 0 || fps_den <= 0) return {};
    const auto seconds = [&](std::size_t frame) {
        return static_cast<double>(static_cast<std::int64_t>(frame) * fps_den) / static_cast<double>(fps_num);
    };
    std::vector<double> durations;
    std::size_t start = 0;
    for (const std::size_t cut : cuts) {
        durations.push_back(seconds(cut) - seconds(start));
        start = cut;
    }
    durations.push_back(seconds(frames_) - seconds(start)); // to one past the last frame
    return durations;
}

double compare_scenes(std::span<const double> a, std::span<const double> b) {
    const double total_a = py::sum(a), total_b = py::sum(b);
    if (a.empty() || b.empty() || total_a == 0 || total_b == 0) return 0.0;
    const std::size_t n = a.size(), m = b.size();
    // the cheapest path through the table of differences, stepping right, down or both
    const double inf = std::numeric_limits<double>::infinity();
    std::vector<double> previous(m, inf), row(m, inf);
    for (std::size_t i = 0; i < n; i++) {
        for (std::size_t j = 0; j < m; j++) {
            const double cost = std::fabs(a[i] / total_a - b[j] / total_b);
            double best = inf;
            if (i == 0 && j == 0) best = 0;
            if (i > 0 && j > 0) best = std::min(best, previous[j - 1]);
            if (j > 0) best = std::min(best, row[j - 1]);
            if (i > 0) best = std::min(best, previous[j]);
            row[j] = cost + best;
        }
        previous.swap(row);
    }
    return 1 / (1 + previous[m - 1]);
}

} // namespace rtk::video_renamer
