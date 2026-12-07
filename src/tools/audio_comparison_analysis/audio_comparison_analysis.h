// Audio Comparison Analysis: several copies of the same sound (another
// release's, another codec's) measured, scored and ranked, each on its own
// and, when one is named the reference, against it. Port of
// python/remux_toolkit/tools/audio_comparison_analysis/.
//
// A track is decoded by our ffmpeg to 32-bit floats in the tool's temp folder
// and mapped from there, so a two-hour 7.1 track is never held in memory; the
// file is removed as soon as it is mapped.
//
// Where it is not the Python tool, on the maintainer's word (docs/TOOLS.md):
// any audio track of a file can be taken, not only its first; two tracks that
// are the same sound are said to be; and two that have nothing to do with one
// another are said not to match.

#ifndef RTK_TOOLS_AUDIO_COMPARISON_ANALYSIS_H
#define RTK_TOOLS_AUDIO_COMPARISON_ANALYSIS_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/error.h"

namespace rtk::audio_comparison_analysis {

// ---- the settings ----

struct Settings {
    int target_sample_rate = 48000, fft_size = 4096, hop_length = 1024;
    double cutoff_db_below_peak = 60;
    double shelf_low_hz = 14000, shelf_high_hz = 18000, shelf_drop_db = 24;
    double clip_threshold = 0.985, clip_ratio_warn = 0.001;
    int limiting_window_ms = 100;
    double limiting_ratio = 0.005, limiting_heatmap_block_seconds = 1.0;
    int limiting_waveform_segments = 3;
    double clip_heatmap_block_seconds = 5.0;
    double phase_inversion_threshold = -0.8;
    double bitrate_reference_kbps = 320;
    double dr_block_seconds = 3.0, dr_silence_db = -60.0, dr_top_percent = 0.2;
    double brickwall_dr_db = 8.0, target_dr_min = 13.0, target_dr_max = 16.0;
    double nr_ratio_db = 12.0;
    double eq_muffle_drop_db = 4.5, eq_boom_boost_db = 3.5, eq_muffle_low_hz = 2000, eq_muffle_high_hz = 7000,
           eq_boom_center_hz = 120, eq_boom_band_hz = 40;
    double f0_segment_seconds = 10.0, f0_segment_offset_ratio = 0.35;
    double pal_speed_ratio = 1.0416667, pitch_semitone_shift = 0.7, pitch_tolerance_ratio = 0.006;
    double channel_swap_corr_threshold = 0.85;
    double lfe_rolloff_hz = 120, lfe_high_ratio_db = -15.0;
    double glitch_diff_threshold = 0.6;
    int glitch_max_count = 20;
    double true_peak_dbfs = -1.0;
    double dialog_band_low_hz = 300, dialog_band_high_hz = 3000, presence_band_low_hz = 3000,
           presence_band_high_hz = 8000, dialog_balance_warn_db = 6.0;
    double loudness_diff_warn_db = 2.5, mastering_diff_penalty_db = 4.0, dialogue_clarity_penalty = 30.0;
    int decode_error_limit = 10;
    double decode_duration_tolerance_s = 0.5;
    double pair_corr_fake_threshold = 0.98, lfe_dead_rms_db = -90.0;
    double sync_step_warn_ms = 5.0;
    int mel_bins = 128;
    double weight_frequency = 15, weight_dynamic_range = 30, weight_cleanliness = 35, weight_efficiency = 0,
           weight_format = 5, weight_dialogue = 5, weight_mastering = 10;
};

// Each setting by name, with what the page shows of it: its box's range and step, and what it does.
struct SettingInfo {
    std::string_view key, label, group, tip;
    double low, high, step;
    int decimals; // 0: a whole number
    int Settings::*whole = nullptr;
    double Settings::*number = nullptr;

    double get(const Settings &s) const { return whole ? static_cast<double>(s.*whole) : s.*number; }
    void set(Settings &s, double value) const {
        if (whole)
            s.*whole = static_cast<int>(value);
        else
            s.*number = value;
    }
};
std::span<const SettingInfo> settings_info();

// ---- what is compared ----

// An audio track of a file, as ffprobe describes it.
struct Track {
    int index = 0; // the stream's number in the file
    std::string codec, language, title;
    int channels = 0;
    double bitrate_kbps = 0;   // 0: not stated
    double start_s = 0;        // how late it starts in its file
    std::string label() const; // "#2 eng, eac3 2.0, 224 kb/s, "Commentary""
};
std::vector<Track> audio_tracks(const std::string &path, const std::atomic<bool> *cancel = nullptr);

struct Source {
    std::string path;
    int stream = -1; // Track::index; -1: the file's first audio track
};

// ---- what is found ----

using Range = std::pair<double, double>;

struct Plots {
    // a spectrum: decibels at each frequency (evenly spaced from 0 to half the sample rate)
    std::vector<float> difference_db; // candidate minus reference; empty without one
    // pictures, row after row from the lowest: `columns` places in time
    struct Map {
        std::size_t rows = 0, columns = 0;
        std::vector<float> values;
    };
    Map mel_db;                  // the spectrogram, its rows mel bins, 0 the loudest and -80 the least
    Map delta_db;                // candidate minus reference over time, its rows even in frequency; empty without one
    std::vector<float> clipping; // each block's share of clipped samples
    double clipping_block_s = 0;
    std::vector<float> limiting; // each block's worst window
    double limiting_block_s = 0;
    struct Wave {
        double start_s = 0, end_s = 0;
        std::vector<float> samples;
    };
    std::vector<Wave> limited; // the first stretches that are held at the limit
};

struct Result {
    std::size_t source = 0; // which of the sources this is
    std::string path;
    std::string name; // the file's name; with its folder's when another of the files is called the same
    int stream = -1;
    std::string track; // its label
    bool is_reference = false, has_reference = false;

    double duration_s = 0;
    int sample_rate = 0, channels = 0;
    std::string codec_name, codec_profile;
    std::optional<bool> is_lossless;
    double start_s = 0; // how late the track starts in its file (not part of the sound compared)
    std::optional<int>
        dialnorm; // AC-3, E-AC-3: how loud the dialogue is said to be, in dB (-23); -31 asks for no change

    // "", or that this is the reference's very sound: "identical", or "shifted" (the same samples, later or earlier)
    std::string same_sound;
    double same_sound_shift_s = 0;

    double peak = 0, rms = 0, dr_db = 0;
    int dr_blocks_used = 0;
    double loudness_db = 0, loudness_range_db = 0, loudness_offset_db = 0, dialog_balance_db = 0, true_peak_db = 0;
    double freq_cutoff_hz = 0;
    bool shelf_detected = false, reencode_detected = false;
    double nr_filtered = 0, eq_muffle_db = 0, eq_boom_db = 0;
    std::vector<std::string> eq_warnings;
    double clipping_ratio = 0;
    bool clipping_detected = false;
    double center_clipping_ratio = 0;
    bool center_clipping_detected = false;
    double center_nr_filtered = 0;
    bool phase_inversion = false, fake_multichannel = false, surround_swap_detected = false, lfe_rolloff_error = false;
    std::optional<double> pitch_ratio;
    bool speed_shift_detected = false, pitch_shift_detected = false;

    double alignment_offset_s = 0, alignment_confidence = 0, aligned_duration_s = 0;
    std::string alignment_method = "none"; // "none", "scc", "unmatched"
    bool alignment_failed = false;
    std::string alignment_warning;
    bool sync_step_detected = false;
    double sync_step_time_s = 0, sync_step_delta_ms = 0;

    std::optional<double> bitrate_kbps;
    bool bitrate_bloat = false;
    double file_size_mb = 0;

    double freq_score = 0, dr_score = 0, cleanliness_score = 0, efficiency_score = 0, format_score = 0,
           dialogue_score = 0, mastering_score = 0;
    std::vector<std::pair<std::string, double>> penalties; // taken off the weighted score
    double base_score = 0, score = 0;
    std::string quality_grade, summary;

    std::vector<double> glitch_timestamps;
    std::vector<Range> limiting_segments;
    double stereo_width = 0, lr_level_imbalance_db = 0, lr_noise_floor_diff_db = 0;
    bool lr_imbalance_detected = false;
    double center_bass_loss_db = 0;

    int decode_errors = 0;
    double container_duration_s = 0, duration_mismatch_s = 0;
    bool decode_damaged = false;
    std::vector<Range> damaged_regions;
    std::vector<std::pair<std::string, double>> channel_corr_pairs;
    std::vector<double> channel_rms_db;
    bool lfe_dead = false;
    std::vector<std::string> fake_reasons;
    bool disqualified = false;
    std::vector<std::string> disqualify_reasons;

    Plots plots;
};

// What each file is called where they are told apart: its name, with its folder in front when two are called the same.
std::vector<std::string> short_names(const std::vector<Source> &sources);

struct Events {
    std::function<void(double fraction)> progress;
    std::function<void(const std::string &text)> status;
};

// Every source, best first (what is disqualified last). reference: which of
// them the others are held against, if any. An error: a file could not be
// read, or it was stopped ("Stopped.").
rtk::Result<std::vector<Result>> analyze(const std::vector<Source> &sources, std::optional<std::size_t> reference,
                                         const Settings &settings, const std::string &temp_folder,
                                         const Events &events = {}, const std::atomic<bool> *cancel = nullptr);

// What can be said before any score: which tracks are the very same sound,
// and what differs about them all the same (the volume tag, the start). Empty
// when there is nothing of the kind.
std::string same_sound_text(const std::vector<Result> &results);
// The file kept, and why; what was disqualified.
std::string verdict_text(const std::vector<Result> &results);
// The short marks of a result ("Lossy", "Spectral shelf"), as the page shows them.
std::vector<std::string> flags(const Result &result, const Settings &settings);
// Everything found, and the settings it was found with, as JSON (what Export writes). The plots are left out.
std::string to_json(const std::vector<Result> &results, const Settings &settings);

} // namespace rtk::audio_comparison_analysis

#endif
