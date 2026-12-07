// What the renamer's modes make of a stretch of sound or of a picture, and
// how alike two of those are. Ports of the Python tool's matchers and of the
// library calls under them (librosa, scipy, Pillow, imagehash), each made to
// give the numbers the library gives:
//
//   peak, invariant   the spectrogram's peaks paired up into hashes (the
//                     idea of Shazam's fingerprint). matchers/audio/
//                     peak_matcher.py and invariant_matcher.py
//   mfcc              13 MFCCs averaged over time. matchers/audio/mfcc.py
//   phash             a perceptual hash and a difference hash of a picture.
//                     matchers/video/phash.py (imagehash.phash, .dhash)
//
// Sound comes in as 32-bit float samples at 22050 Hz, one channel; a picture
// as 8-bit RGB.

#ifndef RTK_TOOLS_VIDEO_RENAMER_FEATURES_H
#define RTK_TOOLS_VIDEO_RENAMER_FEATURES_H

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rtk::video_renamer {

// ---- peak and invariant fingerprints ----

// A hash (the first 10 bytes of a SHA-1) and the time, in spectrogram frames, of the peak it starts at.
using PeakFingerprint = std::unordered_map<std::string, int>;

enum class PeakKind { Peak, Invariant };
// Nothing when the sound has too few peaks to tell it by (under 10; under 20 for the invariant kind).
std::optional<PeakFingerprint> peak_fingerprint(std::span<const float> audio, PeakKind kind);
// The share of the smaller fingerprint's hashes that are in both and the same time apart, 0 to 1.
double compare_peaks(const PeakFingerprint &a, const PeakFingerprint &b);
// A hash as the Python tool writes it: 20 hex digits.
std::string peak_hash_hex(const std::string &hash);

// ---- MFCC ----

// librosa.feature.mfcc(y, sr=22050, n_mfcc=13) averaged over time: 13 numbers.
std::vector<float> mfcc_features(std::span<const float> audio);
// The cosine of the angle between two of them.
double cosine_similarity(std::span<const float> a, std::span<const float> b);

// ---- picture hashes ----

// imagehash.phash(image, hash_size=16) and imagehash.dhash(image, hash_size=16), each as its 64 hex digits.
struct PictureHash {
    std::string phash, dhash;
};
PictureHash picture_hash(std::span<const std::uint8_t> rgb, int width, int height);
// How alike two runs of picture hashes are (0 to 1), and the shift, -5 to 5, at which they are most alike.
std::pair<double, int> compare_picture_hashes(const std::vector<PictureHash> &a, const std::vector<PictureHash> &b);

// Pillow's image.convert("L").resize((out_width, out_height), LANCZOS), for the tests.
std::vector<std::uint8_t> grey_resized(std::span<const std::uint8_t> rgb, int width, int height, int out_width,
                                       int out_height);

} // namespace rtk::video_renamer

#endif
