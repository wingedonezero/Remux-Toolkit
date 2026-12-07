// What the measurements come to: the scores, the grade, the sentences.

#include <algorithm>
#include <cmath>
#include <format>
#include <map>

#include <json.hpp>

#include "base/pyos.h"
#include "tools/audio_comparison_analysis/dsp.h"
#include "tools/audio_comparison_analysis/internal.h"

namespace rtk::audio_comparison_analysis {

namespace {

double score_dynamic_range(double dr_db, const Settings &s) {
    if (dr_db <= 0 || dr_db < s.brickwall_dr_db) return 0.0;
    if (dr_db < s.target_dr_min) return (dr_db - s.brickwall_dr_db) / (s.target_dr_min - s.brickwall_dr_db) * 60.0;
    if (dr_db < s.target_dr_max) return 60.0 + (dr_db - s.target_dr_min) / (s.target_dr_max - s.target_dr_min) * 40.0;
    return 100.0;
}

std::string grade(const Result &r) {
    if (r.disqualified) return "DQ";
    return r.score >= 90 ? "A" : r.score >= 80 ? "B" : r.score >= 70 ? "C" : r.score >= 60 ? "D" : "F";
}

// The parts by their weights, less what each fault costs.
void weigh(Result &r, const Settings &s) {
    r.base_score = (r.freq_score * s.weight_frequency + r.dr_score * s.weight_dynamic_range +
                    r.cleanliness_score * s.weight_cleanliness + r.efficiency_score * s.weight_efficiency +
                    r.format_score * s.weight_format + r.dialogue_score * s.weight_dialogue +
                    r.mastering_score * s.weight_mastering) /
                   100.0;
    r.penalties.clear();
    const auto take = [&](const char *what, double points) { r.penalties.emplace_back(what, points); };
    // (a lossless track that lacks highs most likely never had them)
    if (const double p = r.nr_filtered * 20.0 * (r.is_lossless == true ? 0.25 : 1.0); p > 1.0)
        take("noise_reduction", p);
    if (r.eq_muffle_db <= -s.eq_muffle_drop_db)
        take("muffled_eq", 10.0 + 10.0 * std::min(1.0, (-r.eq_muffle_db - s.eq_muffle_drop_db) /
                                                           std::max(1e-6, s.eq_muffle_drop_db)));
    if (const auto spots = static_cast<double>(r.limiting_segments.size()); spots > 1) {
        const double t = std::min(1.0, (spots - 1) / 29.0);
        take("sustained_limiting", 25.0 * t * t);
    }
    if (r.phase_inversion) take("phase_inversion", 5.0);
    if (r.surround_swap_detected) take("channel_swap", 8.0);
    if (r.true_peak_db > s.true_peak_dbfs)
        take("true_peak",
             1.0 + 4.0 * std::min(1.0, (r.true_peak_db - s.true_peak_dbfs) / std::max(1e-6, -s.true_peak_dbfs)));
    if (const double p = std::min(10.0, r.lr_level_imbalance_db * 2.0); r.lr_imbalance_detected && p > 1.0)
        take("lr_imbalance", p);
    if (r.center_bass_loss_db >= 6.0) take("center_bass_loss", std::min(15.0, (r.center_bass_loss_db - 5.0) * 1.5));
    double total = 0;
    for (const auto &[what, points] : r.penalties) total += points;
    r.score = std::max(0.0, r.base_score - total);
    r.quality_grade = grade(r);
}

std::string summary(const Result &r, const Settings &s) {
    std::vector<std::string> parts;
    const auto add = [&](std::string text) { parts.push_back(std::move(text)); };
    const auto join = [](const std::vector<std::string> &list, const char *between) {
        std::string out;
        for (const std::string &text : list) out += (out.empty() ? "" : between) + text;
        return out;
    };
    if (r.disqualified) add("DISQUALIFIED: " + join(r.disqualify_reasons, "; "));
    if (r.decode_damaged) {
        std::vector<std::string> regions;
        for (std::size_t i = 0; i < r.damaged_regions.size() && i < 3; i++)
            regions.push_back(std::format("~{:.0f}-{:.0f}s", r.damaged_regions[i].first, r.damaged_regions[i].second));
        if (!regions.empty()) add("Damaged regions " + join(regions, ", "));
    } else if (r.decode_errors) {
        add(std::format("Decoder errors: {}", r.decode_errors));
    }
    if (r.lfe_dead && !r.disqualified) add("Dead LFE channel");
    if (r.sync_step_detected)
        add(std::format("Sync step {:+.1f} ms at ~{:.0f}s (post-step comparison unreliable)", r.sync_step_delta_ms,
                        r.sync_step_time_s));
    if (r.reencode_detected)
        add("RE-ENCODE DETECTED (no energy above 18 kHz)");
    else if (r.shelf_detected)
        add(std::format("Spectral shelf detected near {} Hz", static_cast<int>(r.freq_cutoff_hz)));
    else
        add(std::format("Frequency response up to {} Hz", static_cast<int>(r.freq_cutoff_hz)));
    if (!r.eq_warnings.empty()) add(join(r.eq_warnings, ", "));
    add(std::format("Crest factor {:.1f} dB", r.dr_db));
    if (r.loudness_range_db > 0) add(std::format("Loudness range {:.1f} dB", r.loudness_range_db));
    if (r.is_lossless) add(*r.is_lossless ? "Lossless source detected" : "Lossy source detected");
    if (r.clipping_detected || r.true_peak_db >= -0.1) add("True-peak clipping risk");
    if (std::fabs(r.loudness_offset_db) >= s.loudness_diff_warn_db)
        add(std::format("Loudness offset {:+.1f} dB", r.loudness_offset_db));
    if (std::fabs(r.dialog_balance_db) >= s.dialog_balance_warn_db)
        add(r.dialog_balance_db < 0 ? "Presence boost (dialog recessed)" : "Dialog-heavy balance");
    if (r.surround_swap_detected) add("Surround channel swap detected");
    if (r.lfe_rolloff_error) add("LFE roll-off error");
    if (r.center_nr_filtered > 0.3 || r.nr_filtered > 0.3) add("Excessive NR/Filtered highs");
    if (r.phase_inversion) add("Phase inversion detected");
    if (r.fake_multichannel) add("Fake multichannel remix");
    if (r.bitrate_bloat) add("Possible bitrate bloat");
    if (!r.glitch_timestamps.empty()) add(std::format("Transient spikes: {}", r.glitch_timestamps.size()));
    if (r.speed_shift_detected) add("PAL speed shift");
    if (r.pitch_shift_detected) add("Pitch shift");
    if (r.alignment_failed && !r.alignment_warning.empty()) add("Alignment warning: " + r.alignment_warning);
    if (!r.limiting_segments.empty()) add(std::format("Limiting hot spots: {}", r.limiting_segments.size()));
    if (r.stereo_width > 0 && r.stereo_width < 0.3) add("Narrow soundstage");
    if (r.stereo_width > 0.7) add("Wide soundstage");
    if (r.lr_imbalance_detected) add(std::format("L/R imbalance ({:.1f} dB)", r.lr_level_imbalance_db));
    if (r.center_bass_loss_db >= 6.0) add(std::format("Center bass loss ({:.1f} dB)", r.center_bass_loss_db));
    return join(parts, "; ");
}

std::string name_of(const Result &r) {
    return r.name + " (" + r.track + ")";
}

} // namespace

std::vector<std::string> short_names(const std::vector<Source> &sources) {
    std::vector<std::string> names;
    for (const Source &mine : sources) {
        const std::string name = py::basename(mine.path);
        // (the same file twice, for two of its tracks, needs no telling apart by folder)
        const bool clash = std::any_of(sources.begin(), sources.end(), [&](const Source &other) {
            return other.path != mine.path && py::basename(other.path) == name;
        });
        names.push_back(clash ? py::basename(py::dirname(mine.path)) + "/" + name : name);
    }
    return names;
}

void score_first(Result &r, const Settings &s, double mean_abs_diff_db) {
    r.freq_score = std::clamp(r.freq_cutoff_hz / (r.sample_rate / 2.0) * 100.0, 0.0, 100.0);
    if (r.shelf_detected) r.freq_score = std::max(0.0, r.freq_score - 50.0);
    r.dr_score = score_dynamic_range(r.dr_db, s);
    // clipping itself; a hot peak only of a lossy track (of a lossless one it is how the source is)
    r.cleanliness_score = 100.0 - std::min(100.0, r.clipping_ratio * 100000);
    if (r.true_peak_db >= s.true_peak_dbfs && r.is_lossless == false) r.cleanliness_score -= 30.0;
    if (r.phase_inversion) r.cleanliness_score -= 30.0;
    if (std::fabs(r.dialog_balance_db) >= s.dialog_balance_warn_db) r.cleanliness_score -= 10.0;
    r.cleanliness_score = std::max(0.0, r.cleanliness_score);
    r.efficiency_score = 50.0;
    r.format_score = !r.is_lossless ? 50.0 : *r.is_lossless ? 100.0 : 60.0;
    r.dialogue_score = 100.0;
    if (r.center_clipping_ratio > 0) r.dialogue_score -= std::min(60.0, r.center_clipping_ratio * 100000);
    if (r.center_nr_filtered > 0) r.dialogue_score -= r.center_nr_filtered * s.dialogue_clarity_penalty;
    r.dialogue_score = std::max(0.0, r.dialogue_score);
    r.mastering_score = std::max(0.0, 100.0 - mean_abs_diff_db * s.mastering_diff_penalty_db);
    weigh(r, s);
}

void score_together(std::vector<Result> &results, const Settings &s) {
    if (results.size() > 1) {
        // how loud each is against the middle one
        std::vector<double> levels;
        for (const Result &r : results)
            if (r.loudness_db > -120.0) levels.push_back(r.loudness_db);
        if (!levels.empty()) {
            const double middle = median(levels);
            for (Result &r : results) {
                r.loudness_offset_db = r.loudness_db - middle;
                if (const double off = std::fabs(r.loudness_offset_db); off >= s.loudness_diff_warn_db)
                    r.cleanliness_score = std::max(
                        0.0, r.cleanliness_score - std::min(30.0, (off - s.loudness_diff_warn_db) * 5.0 + 10.0));
            }
        }
        const auto [small, large] =
            std::minmax_element(results.begin(), results.end(),
                                [](const Result &a, const Result &b) { return a.file_size_mb < b.file_size_mb; });
        if (const double least = small->file_size_mb, most = large->file_size_mb; most > least)
            for (Result &r : results) r.efficiency_score = (most - r.file_size_mb) / (most - least) * 100.0;
        for (Result &r : results) weigh(r, s);
    }
    for (Result &r : results) r.summary = summary(r, s);
    std::stable_sort(results.begin(), results.end(), [](const Result &a, const Result &b) {
        return a.disqualified != b.disqualified ? b.disqualified : a.score > b.score;
    });
}

std::string same_sound_text(const std::vector<Result> &results) {
    const auto ref = std::find_if(results.begin(), results.end(), [](const Result &r) { return r.is_reference; });
    if (ref == results.end()) return {};
    std::string text;
    for (const Result &r : results) {
        if (r.same_sound.empty()) continue;
        text += std::format("{}SAME AUDIO: {} is the same sound as the reference, {}, sample for sample{}. "
                            "Neither is better than the other.",
                            text.empty() ? "" : "\n", name_of(r), name_of(*ref),
                            r.same_sound == "shifted"
                                ? std::format(", {:.1f} ms {}", std::fabs(r.same_sound_shift_s) * 1000.0,
                                              r.same_sound_shift_s > 0 ? "later" : "earlier")
                                : std::string());
        if (r.dialnorm && ref->dialnorm && *r.dialnorm != *ref->dialnorm)
            text += std::format(
                " Their volume tags (dialnorm) differ: {} dB against the reference's {} dB, so a player that heeds "
                "them plays it {} dB {}.",
                *r.dialnorm, *ref->dialnorm, std::abs(*r.dialnorm - *ref->dialnorm),
                *r.dialnorm < *ref->dialnorm ? "louder" : "quieter");
        if (const double apart = (r.start_s - ref->start_s) * 1000.0; std::fabs(apart) >= 0.5)
            text += std::format(" In its file it starts {:.0f} ms {} than the reference does in its own.",
                                std::fabs(apart), apart > 0 ? "later" : "earlier");
    }
    return text;
}

std::string verdict_text(const std::vector<Result> &results) {
    if (results.empty()) return {};
    std::string text;
    if (const Result &best = results.front(); !best.disqualified) {
        // what scores the same to the last digit, or is the same sound, is not a worse copy
        std::string equals;
        for (std::size_t i = 1; i < results.size(); i++)
            if (!results[i].disqualified && std::fabs(results[i].score - best.score) < 1e-9)
                equals += ", " + name_of(results[i]);
        text = std::format("Best Copy: {}{}\nReason: {} (Grade {}, Score {:.1f})", name_of(best),
                           equals.empty() ? "" : "  -  level with it" + std::string(equals.replace(0, 1, ":")),
                           best.summary, best.quality_grade, best.score);
    } else {
        text = "No usable track: every file was disqualified.";
    }
    for (const Result &r : results) {
        if (!r.disqualified) continue;
        std::string why;
        for (const std::string &reason : r.disqualify_reasons) why += (why.empty() ? "" : "; ") + reason;
        text += "\nDisqualified: " + name_of(r) + " - " + why;
    }
    return text;
}

std::vector<std::string> flags(const Result &r, const Settings &s) {
    std::vector<std::string> out;
    const auto mark = [&](bool is, const char *text) {
        if (is) out.emplace_back(text);
    };
    mark(r.disqualified, "DISQUALIFIED");
    mark(!r.same_sound.empty(), "Same audio as reference");
    mark(r.decode_damaged, "Corrupt stream");
    mark(r.lfe_dead, "Dead LFE");
    mark(r.sync_step_detected, "Sync step");
    mark(r.is_reference, "Reference");
    mark(r.reencode_detected, "RE-ENCODE DETECTED");
    mark(r.shelf_detected, "Spectral shelf");
    mark(r.nr_filtered != 0 || r.center_nr_filtered != 0, "Excessive NR/Filtered");
    mark(!r.eq_warnings.empty(), "EQ delta warning");
    mark(r.dialog_balance_db <= -s.dialog_balance_warn_db, "Presence boost");
    mark(r.dialog_balance_db >= s.dialog_balance_warn_db, "Dialog-heavy");
    mark(r.clipping_detected || r.true_peak_db >= -0.1, "True-peak clipping risk");
    mark(r.phase_inversion, "Phase inversion");
    mark(r.fake_multichannel, "Fake multichannel");
    mark(r.surround_swap_detected, "Surround swap");
    mark(r.lfe_rolloff_error, "LFE roll-off");
    mark(r.bitrate_bloat, "Bitrate bloat");
    mark(r.is_lossless == true, "Lossless");
    mark(r.is_lossless == false, "Lossy");
    mark(std::fabs(r.loudness_offset_db) >= s.loudness_diff_warn_db, "Loudness offset");
    mark(!r.glitch_timestamps.empty(), "Transient spikes");
    mark(r.speed_shift_detected, "PAL speed shift");
    mark(r.pitch_shift_detected, "Pitch shift");
    mark(!r.limiting_segments.empty(), "Limiting hotspots");
    mark(r.alignment_failed, "Not the same audio");
    return out;
}

std::string to_json(const std::vector<Result> &results, const Settings &settings) {
    using nlohmann::json;
    json out = {{"settings", json::object()}, {"results", json::array()}};
    for (const SettingInfo &info : settings_info()) {
        if (info.whole)
            out["settings"][std::string(info.key)] = settings.*info.whole;
        else
            out["settings"][std::string(info.key)] = settings.*info.number;
    }
    const auto maybe = [](const auto &value) { return value ? json(*value) : json(nullptr); };
    const auto pairs = [](const std::vector<std::pair<std::string, double>> &list) {
        json made = json::object();
        for (const auto &[key, value] : list) made[key] = value;
        return made;
    };
    for (const Result &r : results)
        out["results"].push_back(
            {{"path", r.path},
             {"name", r.name},
             {"stream", r.stream},
             {"track", r.track},
             {"is_reference", r.is_reference},
             {"duration_s", r.duration_s},
             {"sample_rate", r.sample_rate},
             {"channels", r.channels},
             {"codec_name", r.codec_name},
             {"codec_profile", r.codec_profile},
             {"is_lossless", maybe(r.is_lossless)},
             {"start_s", r.start_s},
             {"dialnorm", maybe(r.dialnorm)},
             {"same_sound", r.same_sound},
             {"same_sound_shift_s", r.same_sound_shift_s},
             {"peak", r.peak},
             {"rms", r.rms},
             {"dr_db", r.dr_db},
             {"dr_blocks_used", r.dr_blocks_used},
             {"loudness_db", r.loudness_db},
             {"loudness_range_db", r.loudness_range_db},
             {"loudness_offset_db", r.loudness_offset_db},
             {"dialog_balance_db", r.dialog_balance_db},
             {"true_peak_db", r.true_peak_db},
             {"freq_cutoff_hz", r.freq_cutoff_hz},
             {"shelf_detected", r.shelf_detected},
             {"reencode_detected", r.reencode_detected},
             {"nr_filtered", r.nr_filtered},
             {"eq_muffle_db", r.eq_muffle_db},
             {"eq_boom_db", r.eq_boom_db},
             {"eq_warnings", r.eq_warnings},
             {"clipping_ratio", r.clipping_ratio},
             {"clipping_detected", r.clipping_detected},
             {"center_clipping_ratio", r.center_clipping_ratio},
             {"center_clipping_detected", r.center_clipping_detected},
             {"center_nr_filtered", r.center_nr_filtered},
             {"phase_inversion", r.phase_inversion},
             {"fake_multichannel", r.fake_multichannel},
             {"surround_swap_detected", r.surround_swap_detected},
             {"lfe_rolloff_error", r.lfe_rolloff_error},
             {"pitch_ratio", maybe(r.pitch_ratio)},
             {"speed_shift_detected", r.speed_shift_detected},
             {"pitch_shift_detected", r.pitch_shift_detected},
             {"alignment_offset_s", r.alignment_offset_s},
             {"alignment_confidence", r.alignment_confidence},
             {"aligned_duration_s", r.aligned_duration_s},
             {"alignment_method", r.alignment_method},
             {"alignment_failed", r.alignment_failed},
             {"alignment_warning", r.alignment_warning.empty() ? json(nullptr) : json(r.alignment_warning)},
             {"sync_step_detected", r.sync_step_detected},
             {"sync_step_time_s", r.sync_step_detected ? json(r.sync_step_time_s) : json(nullptr)},
             {"sync_step_delta_ms", r.sync_step_delta_ms},
             {"bitrate_kbps", maybe(r.bitrate_kbps)},
             {"bitrate_bloat", r.bitrate_bloat},
             {"file_size_mb", r.file_size_mb},
             {"freq_score", r.freq_score},
             {"dr_score", r.dr_score},
             {"cleanliness_score", r.cleanliness_score},
             {"efficiency_score", r.efficiency_score},
             {"format_score", r.format_score},
             {"dialogue_score", r.dialogue_score},
             {"mastering_score", r.mastering_score},
             {"score_explain",
              {{"base_score", r.base_score}, {"final_score", r.score}, {"penalties", pairs(r.penalties)}}},
             {"quality_grade", r.quality_grade},
             {"score", r.score},
             {"summary", r.summary},
             {"glitch_timestamps", r.glitch_timestamps},
             {"limiting_segments", r.limiting_segments},
             {"stereo_width", r.stereo_width},
             {"lr_level_imbalance_db", r.lr_level_imbalance_db},
             {"lr_noise_floor_diff_db", r.lr_noise_floor_diff_db},
             {"lr_imbalance_detected", r.lr_imbalance_detected},
             {"center_bass_loss_db", r.center_bass_loss_db},
             {"decode_errors", r.decode_errors},
             {"container_duration_s", r.container_duration_s},
             {"duration_mismatch_s", r.duration_mismatch_s},
             {"decode_damaged", r.decode_damaged},
             {"damaged_regions", r.damaged_regions},
             {"channel_corr_pairs", pairs(r.channel_corr_pairs)},
             {"channel_rms_db", r.channel_rms_db},
             {"lfe_dead", r.lfe_dead},
             {"fake_reasons", r.fake_reasons},
             {"disqualified", r.disqualified},
             {"disqualify_reasons", r.disqualify_reasons}});
    // (a file name need not be UTF-8)
    return out.dump(2, ' ', false, json::error_handler_t::replace);
}

// ---- the settings ----

std::span<const SettingInfo> settings_info() {
    using S = Settings;
    const auto whole = [](std::string_view key, std::string_view label, std::string_view group, int S::*at, double low,
                          double high, double step, std::string_view tip) {
        return SettingInfo{key, label, group, tip, low, high, step, 0, at, nullptr};
    };
    const auto number = [](std::string_view key, std::string_view label, std::string_view group, double S::*at,
                           double low, double high, double step, int decimals, std::string_view tip) {
        return SettingInfo{key, label, group, tip, low, high, step, decimals, nullptr, at};
    };
    static const std::vector<SettingInfo> list = {
        whole("target_sample_rate", "Target Sample Rate (Hz)", "Spectrum", &S::target_sample_rate, 8000, 192000, 100,
              "Every track is brought to this rate before it is measured, so that they can be compared.\nA track above "
              "it loses what it has "
              "over half this rate."),
        whole("fft_size", "FFT Size", "Spectrum", &S::fft_size, 512, 16384, 512,
              "How many samples each look at the spectrum takes in. More: finer in pitch, coarser in time.\nA number "
              "that is not a power of two "
              "is taken for the next one up."),
        whole("hop_length", "Hop Length", "Spectrum", &S::hop_length, 128, 4096, 128,
              "How many samples further on the next look is. Fewer: finer in time, and slower."),
        whole("mel_bins", "Mel Bins", "Spectrum", &S::mel_bins, 32, 512, 16,
              "How many rows the spectrogram picture has."),
        number(
            "cutoff_db_below_peak", "Cutoff dB Below Peak", "Spectrum", &S::cutoff_db_below_peak, 10, 120, 1, 1,
            "The track is taken to reach up to the highest pitch that is no more than this many dB under its loudest."),
        number("shelf_low_hz", "Shelf Low Hz", "Spectrum", &S::shelf_low_hz, 8000, 22050, 100, 0,
               "Where a sudden end of the highs is looked for (here and 1 kHz higher): the mark of a lossy encode."),
        number(
            "shelf_high_hz", "Shelf High Hz", "Spectrum", &S::shelf_high_hz, 10000, 24000, 100, 0,
            "Up to where the highs behind that place are averaged. Nothing at all above it: \"re-encode detected\"."),
        number("shelf_drop_db", "Shelf Drop dB", "Spectrum", &S::shelf_drop_db, 10, 60, 1, 1,
               "How many dB the level has to fall at that place to be called a shelf (which costs 50 points of the "
               "frequency score)."),

        number("dr_block_seconds", "DR Block Seconds", "Dynamics", &S::dr_block_seconds, 1, 10, 0.5, 2,
               "The track is cut into pieces this long; their levels make the crest factor and the loudness range."),
        number("dr_silence_db", "DR Silence Floor (dB)", "Dynamics", &S::dr_silence_db, -90, -10, 1, 1,
               "A piece quieter than this counts as silence and is left out."),
        number("dr_top_percent", "DR Top Percent", "Dynamics", &S::dr_top_percent, 0.05, 0.5, 0.05, 2,
               "The share of the pieces, the loudest first, that the peak is held against. 0.2 is what DR meters use."),
        number("brickwall_dr_db", "Brickwall DR (dB)", "Dynamics", &S::brickwall_dr_db, 2, 12, 0.5, 1,
               "A crest factor under this scores nothing: the track is squashed flat."),
        number("target_dr_min", "Target DR Min", "Dynamics", &S::target_dr_min, 6, 16, 0.5, 1,
               "A crest factor of this much scores 60 points; under it, fewer, down to none at Brickwall DR."),
        number("target_dr_max", "Target DR Max", "Dynamics", &S::target_dr_max, 8, 20, 0.5, 1,
               "A crest factor of this much or more scores all 100 points."),
        number("loudness_diff_warn_db", "Loudness Diff Warn (dB)", "Dynamics", &S::loudness_diff_warn_db, 0.5, 10, 0.5,
               1,
               "A track this much louder or quieter than the middle one of the list is marked, and its cleanliness "
               "score lowered."),

        number("clip_threshold", "Clip Threshold", "Clipping and Limiting", &S::clip_threshold, 0.1, 1, 0.001, 3,
               "A sample at or over this share of full scale counts as clipped."),
        number("clip_ratio_warn", "Clip Ratio Warn", "Clipping and Limiting", &S::clip_ratio_warn, 0, 0.1, 0.0001, 4,
               "The share of clipped samples from which the track is marked as clipping (0.001: one in a thousand)."),
        number("clip_heatmap_block_seconds", "Clipping Heatmap Block (s)", "Clipping and Limiting",
               &S::clip_heatmap_block_seconds, 1, 30, 1, 1,
               "How much time one bar of the clipping picture stands for."),
        whole("limiting_window_ms", "Limiting Window (ms)", "Clipping and Limiting", &S::limiting_window_ms, 50, 500,
              10, "The length of the pieces that limiting is looked for in."),
        number("limiting_ratio", "Limiting Ratio", "Clipping and Limiting", &S::limiting_ratio, 0.0001, 0.01, 0.0001, 4,
               "The share of a piece's samples at the clip threshold from which it is a limiting hot spot. More than "
               "one hot spot costs points."),
        number("limiting_heatmap_block_seconds", "Limiting Heatmap Block (s)", "Clipping and Limiting",
               &S::limiting_heatmap_block_seconds, 0.5, 5, 0.5, 1,
               "How much time one bar of the limiting picture stands for (it shows the worst piece in it)."),
        whole("limiting_waveform_segments", "Limiting Zoom Segments", "Clipping and Limiting",
              &S::limiting_waveform_segments, 1, 6, 1, "How many of the hot spots can be looked at as waveforms."),
        number(
            "true_peak_dbfs", "True Peak Threshold (dBFS)", "Clipping and Limiting", &S::true_peak_dbfs, -3, 0, 0.1, 1,
            "A peak between the samples over this level costs points: a little for any track, more for a lossy one."),
        number("glitch_diff_threshold", "Glitch Diff Threshold", "Clipping and Limiting", &S::glitch_diff_threshold,
               0.1, 1, 0.05, 2,
               "A jump from one sample to the next of at least this much of full scale is listed as a pop or crackle."),
        whole("glitch_max_count", "Glitch Max Count", "Clipping and Limiting", &S::glitch_max_count, 1, 100, 1,
              "No more pops than this are listed."),

        number("dialog_band_low_hz", "Dialog Band Low (Hz)", "Tone and Dialogue", &S::dialog_band_low_hz, 100, 1000, 10,
               0, "Where speech is taken to start."),
        number("dialog_band_high_hz", "Dialog Band High (Hz)", "Tone and Dialogue", &S::dialog_band_high_hz, 1500, 6000,
               50, 0, "Where the body of speech is taken to end."),
        number("presence_band_low_hz", "Presence Band Low (Hz)", "Tone and Dialogue", &S::presence_band_low_hz, 1500,
               8000, 50, 0, "The band that makes speech clear, from here ..."),
        number("presence_band_high_hz", "Presence Band High (Hz)", "Tone and Dialogue", &S::presence_band_high_hz, 4000,
               16000, 100, 0, "... to here."),
        number("dialog_balance_warn_db", "Dialog Balance Warn (dB)", "Tone and Dialogue", &S::dialog_balance_warn_db, 2,
               15, 0.5, 1,
               "How far apart those two bands may be before the track is marked as dialog-heavy or as having its "
               "presence boosted."),
        number("nr_ratio_db", "NR High/Mid Ratio (dB)", "Tone and Dialogue", &S::nr_ratio_db, 3, 30, 0.5, 1,
               "Without a reference: the highs (6 to 12 kHz) this much under the dialog band look filtered by noise "
               "reduction."),
        number("dialogue_clarity_penalty", "Dialogue Clarity Penalty", "Tone and Dialogue",
               &S::dialogue_clarity_penalty, 5, 60, 5, 1,
               "How many points of the dialogue score heavy noise reduction in the centre costs."),

        number("eq_muffle_drop_db", "EQ Muffle Drop (dB)", "Against the Reference", &S::eq_muffle_drop_db, 1, 12, 0.5,
               1, "The muffle band this much under the reference's: marked as muffled, and 10 to 20 points off."),
        number("eq_muffle_low_hz", "EQ Muffle Low (Hz)", "Against the Reference", &S::eq_muffle_low_hz, 500, 8000, 100,
               0, "The muffle band's low edge."),
        number("eq_muffle_high_hz", "EQ Muffle High (Hz)", "Against the Reference", &S::eq_muffle_high_hz, 1000, 12000,
               100, 0, "The muffle band's high edge."),
        number("eq_boom_boost_db", "EQ Boom Boost (dB)", "Against the Reference", &S::eq_boom_boost_db, 1, 12, 0.5, 1,
               "The bass this much over the reference's: marked as boomy."),
        number("eq_boom_center_hz", "EQ Boom Center (Hz)", "Against the Reference", &S::eq_boom_center_hz, 40, 300, 5,
               0, "The middle of the band looked at for that."),
        number("eq_boom_band_hz", "EQ Boom Band (Hz)", "Against the Reference", &S::eq_boom_band_hz, 10, 120, 5, 0,
               "How far it reaches either way."),
        number("mastering_diff_penalty_db", "Mastering Diff Penalty", "Against the Reference",
               &S::mastering_diff_penalty_db, 0.5, 10, 0.5, 1,
               "Points of the mastering score lost for each dB the tone is off the reference's on average."),
        number("sync_step_warn_ms", "Sync Step Warn (ms)", "Against the Reference", &S::sync_step_warn_ms, 1, 500, 1, 1,
               "The delay to the reference changing for good by more than this along the way is a splice, and is "
               "told.\nDelays more than five times "
               "this apart all over the track: not the same audio."),
        number("f0_segment_seconds", "F0 Segment (s)", "Against the Reference", &S::f0_segment_seconds, 2, 30, 1, 1,
               "How long a stretch the voice's pitch is measured on, for telling a sped-up (PAL) track."),
        number("f0_segment_offset_ratio", "F0 Segment Offset", "Against the Reference", &S::f0_segment_offset_ratio, 0,
               0.9, 0.05, 2, "Where that stretch starts, as a share of the track (0.35: a third of the way in)."),
        number("pal_speed_ratio", "PAL Speed Ratio", "Against the Reference", &S::pal_speed_ratio, 1, 1.1, 0.001, 7,
               "How much higher the pitch is of a film sped up from 24 to 25 frames a second."),
        number("pitch_semitone_shift", "Pitch Shift (semitones)", "Against the Reference", &S::pitch_semitone_shift,
               0.1, 2, 0.1, 1, "Another pitch change that is looked for by its size."),
        number("pitch_tolerance_ratio", "Pitch/Speed Tolerance", "Against the Reference", &S::pitch_tolerance_ratio,
               0.001, 0.02, 0.001, 3, "How near to one of those two the measured pitch has to be."),

        number("phase_inversion_threshold", "Phase Inversion Threshold", "Channels", &S::phase_inversion_threshold, -1,
               0, 0.05, 2, "Left and right as opposite as this (-1: exact opposites) are marked as phase-inverted."),
        number("pair_corr_fake_threshold", "Fake Pair Corr Threshold", "Channels", &S::pair_corr_fake_threshold, 0.8,
               0.999, 0.005, 3,
               "Two channels as alike as this are copies of one another. Mono fronts with copied centre or surrounds: "
               "a fake multichannel track, "
               "disqualified.\nReal mixes are well under 0.9."),
        number("lfe_dead_rms_db", "Dead LFE RMS (dB)", "Channels", &S::lfe_dead_rms_db, -160, -40, 5, 1,
               "An LFE channel quieter than this over the whole track is dead."),
        number("lfe_rolloff_hz", "LFE Rolloff Hz", "Channels", &S::lfe_rolloff_hz, 80, 200, 5, 0,
               "Where the LFE channel should have ended."),
        number("lfe_high_ratio_db", "LFE High Ratio (dB)", "Channels", &S::lfe_high_ratio_db, -30, 0, 1, 1,
               "What lies above that place has to be at least this far under what lies below it."),
        number("channel_swap_corr_threshold", "Channel Swap Corr Threshold", "Channels",
               &S::channel_swap_corr_threshold, 0.5, 0.99, 0.05, 2,
               "A channel that is most like another channel of the reference, and this much like it: swapped."),

        whole("decode_error_limit", "Decode Error Limit", "Damage and Size", &S::decode_error_limit, 1, 100000, 1,
              "So many errors while decoding mean a damaged track, which is disqualified. (One or two at the very "
              "start can be harmless.)"),
        number("decode_duration_tolerance_s", "Decode Duration Tolerance (s)", "Damage and Size",
               &S::decode_duration_tolerance_s, 0.05, 10, 0.1, 2,
               "A track that decodes to this much less or more than it says it lasts has lost frames, and is "
               "disqualified."),
        number("bitrate_reference_kbps", "Bitrate Reference (kbps)", "Damage and Size", &S::bitrate_reference_kbps, 64,
               2000, 10, 0,
               "The bitrate a full-range track needs. One that spends much more than its range asks for is marked as "
               "bloated."),

        number("weight_frequency", "Frequency", "Scoring Weights (%)", &S::weight_frequency, 0, 100, 1, 0,
               "How much the range of the highs counts in the score."),
        number("weight_dynamic_range", "Dynamic Range", "Scoring Weights (%)", &S::weight_dynamic_range, 0, 100, 1, 0,
               "How much the crest factor counts."),
        number("weight_cleanliness", "Cleanliness", "Scoring Weights (%)", &S::weight_cleanliness, 0, 100, 1, 0,
               "How much being free of clipping and hot peaks counts."),
        number("weight_efficiency", "Efficiency", "Scoring Weights (%)", &S::weight_efficiency, 0, 100, 1, 0,
               "How much being the smaller one counts."),
        number("weight_format", "Format", "Scoring Weights (%)", &S::weight_format, 0, 100, 1, 0,
               "How much being lossless counts."),
        number("weight_dialogue", "Dialogue", "Scoring Weights (%)", &S::weight_dialogue, 0, 100, 1, 0,
               "How much a clean centre channel counts."),
        number("weight_mastering", "Mastering", "Scoring Weights (%)", &S::weight_mastering, 0, 100, 1, 0,
               "How much sounding like the reference counts. Without a reference every track has all of it."),
    };
    return list;
}

} // namespace rtk::audio_comparison_analysis
