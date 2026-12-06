// Scene cuts of a video, as PySceneDetect's ContentDetector finds them (the
// Python tool: matchers/video/scene.py, with scenedetect 0.7 under it), and
// how alike two videos' runs of scene lengths are.
//
// Every frame is brought down to about 256 across (OpenCV's bilinear
// resize), turned into hue, saturation and brightness (OpenCV's BGR to HSV),
// and held against the frame before it: the mean change of the three is the
// frame's score. A score of 30 or more is a cut, with PySceneDetect's rule
// that merges cuts closer together than 15 frames. The pieces of OpenCV are
// ported so that they give OpenCV's own numbers.
//
// Frame times are the frame's number over the frame rate: a file whose
// frames are not evenly spaced is timed as if they were.

#ifndef RTK_TOOLS_VIDEO_RENAMER_SCENES_H
#define RTK_TOOLS_VIDEO_RENAMER_SCENES_H

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace rtk::video_renamer {

// cv2.resize(image, (out_width, out_height), interpolation=cv2.INTER_LINEAR) of 8-bit BGR.
std::vector<std::uint8_t> cv_resize_linear(std::span<const std::uint8_t> bgr, int width, int height, int out_width,
                                           int out_height);
// cv2.cvtColor(image, cv2.COLOR_BGR2HSV) of 8-bit BGR: hue 0 to 179, saturation and value 0 to 255.
std::vector<std::uint8_t> cv_bgr_to_hsv(std::span<const std::uint8_t> bgr);

// Fed a video's frames in order; gives the frames a new scene starts at.
class SceneDetector {
  public:
    SceneDetector(int width, int height, double threshold = 30.0, int min_scene_frames = 15);
    // One frame, 8-bit BGR at the video's own size.
    void feed(std::span<const std::uint8_t> bgr);
    std::size_t frames() const { return frames_; }
    const std::vector<std::size_t> &cuts() const { return cuts_; }
    // The scenes' lengths in seconds, first to last; none when no cut was found.
    std::vector<double> scene_durations(std::int64_t fps_num, std::int64_t fps_den) const;
    // The score the last frame fed got.
    double last_score() const { return last_score_; }

  private:
    int width_, height_, small_width_, small_height_;
    double threshold_;
    std::size_t min_frames_;
    std::vector<std::uint8_t> previous_; // the frame before, as HSV
    std::size_t frames_ = 0;
    std::vector<std::size_t> cuts_;
    double last_score_ = 0;
    // the flash filter's state
    std::optional<std::size_t> last_above_;
    bool merge_enabled_ = false, merge_triggered_ = false;
    std::size_t merge_start_ = 0;
};

// How alike two runs of scene lengths are, 0 to 1: each run as shares of its
// whole, the two aligned by dynamic time warping (librosa.sequence.dtw), and
// 1 / (1 + the alignment's cost).
double compare_scenes(std::span<const double> a, std::span<const double> b);

} // namespace rtk::video_renamer

#endif
