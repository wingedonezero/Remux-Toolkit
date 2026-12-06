#include "tools/video_renamer/video_renamer.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <tuple>
#include <variant>

#include <json.hpp>

#include "base/process.h"
#include "base/pyos.h"
#include "base/pytext.h"
#include "base/shared_block.h"
#include "media/chromaprint.h"
#include "media/gpu_worker.h"
#include "media/tools.h"
#include "tools/video_renamer/features.h"
#include "tools/video_renamer/media_io.h"
#include "tools/video_renamer/scenes.h"

namespace rtk::video_renamer {

namespace {

constexpr std::array<Mode, 7> kModes = {{
    {"correlation", "Correlation (Audio)", true},
    {"chromaprint", "Chromaprint (Audio)", true},
    {"peak_matcher", "Peak Matcher (Audio)", true},
    {"invariant_matcher", "Invariant Matcher (Audio)", true},
    {"mfcc", "MFCC (Audio)", true},
    {"phash", "Perceptual Hash (Video)", false},
    {"scene", "Scene Detection (Video)", false},
}};

constexpr int kFeatureRate = 22050;       // the peak and MFCC modes listen at this rate
constexpr double kFeatureSeconds = 120.0; // and to this much of a file

constexpr int kCorrelationRate = 48000;
constexpr double kChunkSeconds = 15.0;
constexpr std::size_t kChunkSamples = static_cast<std::size_t>(kChunkSeconds * kCorrelationRate);

// Runs work(i) for every i below count on up to `workers` threads, and calls
// done(i) on the calling thread as each one ends.
void parallel_for(std::size_t count, int workers, const std::atomic<bool> *cancel,
                  const std::function<void(std::size_t)> &work, const std::function<void(std::size_t)> &done) {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::size_t> finished;
    std::atomic<std::size_t> next{0};
    std::vector<std::thread> threads;
    const std::size_t n = std::min<std::size_t>(count, static_cast<std::size_t>(std::max(workers, 1)));
    for (std::size_t t = 0; t < n; t++)
        threads.emplace_back([&] {
            for (;;) {
                const std::size_t i = next.fetch_add(1);
                if (i >= count) return;
                if (!(cancel && cancel->load())) work(i);
                std::lock_guard lock(mutex);
                finished.push_back(i);
                changed.notify_one();
            }
        });
    for (std::size_t seen = 0; seen < count;) {
        std::unique_lock lock(mutex);
        changed.wait(lock, [&] { return !finished.empty(); });
        std::vector<std::size_t> batch;
        batch.swap(finished);
        lock.unlock();
        for (const std::size_t i : batch) {
            seen++;
            if (done) done(i);
        }
    }
    for (std::thread &t : threads) t.join();
}

// percent as Python's "{:.1%}"
std::string percent1(double score) {
    return std::format("{:.1f}%", score * 100);
}

} // namespace

std::span<const Mode> modes() {
    return kModes;
}

const Mode *find_mode(std::string_view title_or_id) {
    for (const Mode &mode : kModes)
        if (mode.id == title_or_id || mode.title == title_or_id) return &mode;
    return nullptr;
}

// ---- the cache ----

class Cache {
  public:
    std::mutex mutex;
    std::map<std::string, std::vector<StreamInfo>> streams;
    std::map<std::string, std::optional<double>> durations;
    // each kept with what it was made with (the stream, the algorithm, where the stretch starts)
    std::map<std::tuple<std::string, std::int64_t, int>, ChromaprintFingerprint> chromaprint;
    std::map<std::tuple<std::string, std::int64_t, int, int>, std::optional<PeakFingerprint>>
        peaks; // ..., kind, start percent
    std::map<std::tuple<std::string, std::int64_t, int>, std::optional<std::vector<float>>> mfcc;
    std::map<std::pair<std::string, int>, std::optional<std::vector<PictureHash>>> pictures;
    std::map<std::string, std::vector<double>> scenes;

    std::vector<StreamInfo> streams_of(const std::string &path, const std::atomic<bool> *cancel) {
        {
            std::lock_guard lock(mutex);
            if (const auto found = streams.find(path); found != streams.end()) return found->second;
        }
        std::vector<StreamInfo> info = get_stream_info(path, cancel);
        std::lock_guard lock(mutex);
        streams[path] = info;
        return info;
    }

    std::optional<double> duration_of(const std::string &path, const std::atomic<bool> *cancel) {
        {
            std::lock_guard lock(mutex);
            if (const auto found = durations.find(path); found != durations.end()) return found->second;
        }
        const std::optional<double> duration = get_media_duration(path, cancel);
        std::lock_guard lock(mutex);
        durations[path] = duration;
        return duration;
    }
};

std::shared_ptr<Cache> make_cache() {
    return std::make_shared<Cache>();
}

void clear(Cache &cache) {
    std::lock_guard lock(cache.mutex);
    cache.streams.clear();
    cache.durations.clear();
    cache.chromaprint.clear();
    cache.peaks.clear();
    cache.mfcc.clear();
    cache.pictures.clear();
    cache.scenes.clear();
}

// ---- files ----

std::vector<std::string> video_files(const std::string &folder) {
    static constexpr std::array<std::string_view, 6> extensions = {".mkv", ".mp4", ".avi", ".mov", ".ts", ".m2ts"};
    std::vector<std::string> out;
    const std::function<void(const std::string &)> walk = [&](const std::string &dir) {
        const py::Listing listing = py::listdir_walk(dir);
        for (const std::string &name : listing.files) {
            const std::string ext = py::splitext(name).second;
            if (std::find(extensions.begin(), extensions.end(), ext) != extensions.end())
                out.push_back(py::join(dir, name));
        }
        for (const std::string &name : listing.dirs) {
            const std::string path = py::join(dir, name);
            if (!py::islink(path)) walk(path);
        }
    };
    walk(folder);
    // as a list of paths sorts: folder by folder, name by name
    std::sort(out.begin(), out.end(), [](const std::string &a, const std::string &b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) {
            // "/" ends a name: a shorter folder name sorts before a longer one that starts with it
            const auto rank = [](char c) { return c == '/' ? 0 : static_cast<int>(static_cast<unsigned char>(c)) + 1; };
            return rank(x) < rank(y);
        });
    });
    return out;
}

std::string renamed_path(const std::string &remux, const std::string &reference) {
    const std::string stem = py::splitext(py::basename(reference)).first;
    const std::string suffix = py::splitext(py::basename(remux)).second;
    return py::join(py::dirname(remux), stem + suffix);
}

RenameOutcome rename_files(const std::vector<std::pair<std::string, std::string>> &renames) {
    RenameOutcome outcome;
    for (const auto &[from, to] : renames) {
        if (py::getsize(to) || py::islink(to)) {
            outcome.errors.push_back(std::format("{} already exists", py::basename(to)));
            continue;
        }
        if (std::rename(from.c_str(), to.c_str()) != 0) {
            outcome.errors.push_back(
                std::format("Error renaming {}: {}", py::basename(from), py::oserror_text(errno, from)));
            continue;
        }
        outcome.renamed++;
    }
    return outcome;
}

// ---- correlation ----

std::vector<double> correlation_chunk_times(double duration_s) {
    constexpr int count = 20;
    const double scan_start = duration_s * (5.0 / 100.0), scan_end = duration_s * (95.0 / 100.0);
    const double scannable = (scan_end - scan_start) - kChunkSeconds;
    if (scannable < 0) return {};
    // numpy.linspace(scan_start, scan_start + scannable, 20)
    const double stop = scan_start + scannable, step = (stop - scan_start) / (count - 1);
    std::vector<double> times;
    for (int i = 0; i < count; i++) times.push_back(i == count - 1 ? stop : scan_start + step * i);
    return times;
}

namespace {

// The pieces of the audio that start at those times, one after the other; a
// piece that would run past the audio's end is left out (and those after it).
std::vector<float> chunks_at(const std::vector<float> &audio, const std::vector<double> &times, std::size_t &count) {
    std::vector<float> out;
    count = 0;
    for (const double start_s : times) {
        const auto start = static_cast<std::size_t>(start_s * kCorrelationRate);
        if (start + kChunkSamples > audio.size()) continue;
        out.insert(out.end(), audio.begin() + static_cast<std::ptrdiff_t>(start),
                   audio.begin() + static_cast<std::ptrdiff_t>(start + kChunkSamples));
        count++;
    }
    return out;
}

struct Template {
    std::vector<double> times;
    std::vector<float> chunks; // count pieces of kChunkSamples
    std::size_t count = 0;
};

// The GPU worker, kept running for one run of the matching.
class Correlator {
  public:
    explicit Correlator(const std::atomic<bool> &cancel) : cancel_(cancel) {}

    // (score, delay in ms) of the first `pairs` pieces of each; an error when the worker cannot be had or fails.
    Result<std::pair<float, double>> compare(const float *ref, const float *tgt, std::size_t pairs) {
        if (pairs == 0) return std::pair(0.0f, 0.0);
        if (!session_) {
            auto started = GpuSession::start({"correlate-session"}, 0, cancel_);
            if (!started) return std::unexpected(started.error());
            session_ = std::move(*started);
        }
        const std::size_t bytes = pairs * kChunkSamples * sizeof(float);
        for (auto *block : {&ref_block_, &tgt_block_}) {
            if (!*block) {
                auto made = SharedBlock::create(bytes, "rtk-correlate");
                if (!made) return std::unexpected(made.error());
                block->emplace(std::move(*made));
            } else if ((*block)->size() < bytes) {
                if (auto r = (*block)->resize(bytes); !r) return std::unexpected(r.error());
            }
        }
        std::memcpy(ref_block_->bytes().data(), ref, bytes);
        std::memcpy(tgt_block_->bytes().data(), tgt, bytes);
        const nlohmann::json request = {
            {"pairs", pairs}, {"length", kChunkSamples}, {"ref", ref_block_->path()}, {"tgt", tgt_block_->path()}};
        const auto reply = session_->ask(request.dump());
        if (!reply) return std::unexpected(reply.error());
        const nlohmann::json answer = nlohmann::json::parse(*reply, nullptr, false);
        if (!answer.is_object() || !answer.contains("scores") || !answer.contains("lags"))
            return fail(Msg::GpuWorkerFailed, "GPU worker: an answer that is no answer");
        // the average of the scores, and the middle one of the delays
        float sum = 0;
        std::vector<double> delays;
        for (std::size_t i = 0; i < pairs; i++) {
            sum += static_cast<float>(answer["scores"][i].get<double>());
            delays.push_back((static_cast<double>(answer["lags"][i].get<std::int64_t>()) / 48000.0) * 1000.0);
        }
        std::sort(delays.begin(), delays.end());
        const double median = pairs % 2 ? delays[pairs / 2] : (delays[pairs / 2 - 1] + delays[pairs / 2]) / 2;
        return std::pair(sum / static_cast<float>(pairs), median);
    }

    void finish() {
        if (session_) (void)session_->finish();
        session_.reset();
    }

  private:
    const std::atomic<bool> &cancel_;
    std::unique_ptr<GpuSession> session_;
    std::optional<SharedBlock> ref_block_, tgt_block_;
};

std::optional<std::vector<float>> correlation_audio(const std::string &path, const Settings &settings, Cache &cache,
                                                    const std::atomic<bool> *cancel) {
    const auto stream = pick_audio_stream(cache.streams_of(path, cancel), settings.language);
    if (!stream) return std::nullopt;
    AudioRequest request;
    request.stream = *stream;
    request.sample_rate = kCorrelationRate;
    return extract_audio(path, request, cancel);
}

} // namespace

// ---- chromaprint ----

double compare_chromaprint(const ChromaprintFingerprint &ref, const ChromaprintFingerprint &remux) {
    const std::vector<std::uint32_t> &a = ref.values, &b = remux.values;
    if (a.empty() || b.empty() || ref.duration <= 0 || remux.duration <= 0) return 0.0;
    const double rate = static_cast<double>(a.size()) / ref.duration;
    const auto chunk_len = static_cast<std::size_t>(60 * rate);
    const std::size_t step = std::max<std::size_t>(static_cast<std::size_t>(15 * rate), 1);
    // the chunks of each start every `step` items, as long as a whole one fits
    const auto chunks = [&](std::size_t size) {
        return size + 1 > chunk_len ? (size - chunk_len) / step + 1 : std::size_t{0};
    };
    const std::size_t pairs = std::min(chunks(a.size()), chunks(b.size()));
    if (pairs == 0) return 0.0;
    double sum = 0;
    for (std::size_t p = 0; p < pairs; p++) {
        if (chunk_len == 0) continue; // a chunk of nothing is alike in nothing
        std::uint64_t matches = 0;
        for (std::size_t i = 0; i < chunk_len; i++)
            matches += static_cast<std::uint64_t>(32 - std::popcount(a[p * step + i] ^ b[p * step + i]));
        sum += static_cast<double>(matches) / static_cast<double>(chunk_len * 32);
    }
    return sum / static_cast<double>(pairs);
}

namespace {

std::optional<ChromaprintFingerprint> chromaprint_of(const std::string &path, const Settings &settings, Cache &cache,
                                                     const std::atomic<bool> *cancel) {
    const auto stream = pick_audio_stream(cache.streams_of(path, cancel), settings.language);
    if (!stream) return std::nullopt;
    const std::tuple key(path, *stream, settings.chromaprint_algorithm);
    {
        std::lock_guard lock(cache.mutex);
        if (const auto found = cache.chromaprint.find(key); found != cache.chromaprint.end()) return found->second;
    }
    const auto audio = extract_chromaprint_audio(path, *stream, cancel);
    if (!audio || audio->duration <= 0) return std::nullopt;
    auto values = media::chromaprint_raw(audio->samples, settings.chromaprint_algorithm);
    if (!values || values->empty()) return std::nullopt;
    ChromaprintFingerprint fp{audio->duration, std::move(*values)};
    std::lock_guard lock(cache.mutex);
    cache.chromaprint[key] = fp;
    return fp;
}

// Two minutes of the stream at 22050 Hz, one channel, from that share of the way into the file.
std::optional<std::vector<float>> feature_audio(const std::string &path, std::int64_t stream, double start,
                                                const std::atomic<bool> *cancel) {
    AudioRequest request;
    request.stream = stream;
    request.sample_rate = kFeatureRate;
    request.start_time = start;
    request.duration_limit = kFeatureSeconds;
    return extract_audio(path, request, cancel);
}

std::optional<PeakFingerprint> peaks_of(const std::string &path, PeakKind kind, const Settings &settings, Cache &cache,
                                        const std::atomic<bool> *cancel) {
    const auto duration = cache.duration_of(path, cancel);
    if (!duration) return std::nullopt;
    const auto stream = pick_audio_stream(cache.streams_of(path, cancel), settings.language);
    if (!stream) return std::nullopt;
    const std::tuple key(path, *stream, static_cast<int>(kind), settings.analysis_start_percent);
    {
        std::lock_guard lock(cache.mutex);
        if (const auto found = cache.peaks.find(key); found != cache.peaks.end()) return found->second;
    }
    std::optional<PeakFingerprint> fingerprint;
    if (const auto audio = feature_audio(path, *stream, *duration * (settings.analysis_start_percent / 100.0), cancel);
        audio && !audio->empty())
        fingerprint = peak_fingerprint(*audio, kind);
    if (cancel && cancel->load()) return std::nullopt;
    std::lock_guard lock(cache.mutex);
    cache.peaks[key] = fingerprint;
    return fingerprint;
}

std::optional<std::vector<float>> mfcc_of(const std::string &path, const Settings &settings, Cache &cache,
                                          const std::atomic<bool> *cancel) {
    const auto stream = pick_audio_stream(cache.streams_of(path, cancel), settings.language);
    if (!stream) return std::nullopt;
    const std::tuple key(path, *stream, settings.analysis_start_percent);
    {
        std::lock_guard lock(cache.mutex);
        if (const auto found = cache.mfcc.find(key); found != cache.mfcc.end()) return found->second;
    }
    // a file no longer than the stretch is listened to from its start
    const auto duration = cache.duration_of(path, cancel);
    const double start =
        duration && *duration > kFeatureSeconds ? *duration * (settings.analysis_start_percent / 100.0) : 0.0;
    std::optional<std::vector<float>> features;
    if (const auto audio = feature_audio(path, *stream, start, cancel); audio && !audio->empty())
        features = mfcc_features(*audio);
    if (cancel && cancel->load()) return std::nullopt;
    std::lock_guard lock(cache.mutex);
    cache.mfcc[key] = features;
    return features;
}

// 25 pictures spread over the file's middle, each as its two hashes; nothing when too few could be had.
std::optional<std::vector<PictureHash>> pictures_of(const std::string &path, const Settings &settings, Cache &cache,
                                                    const std::atomic<bool> *cancel) {
    const std::pair key(path, settings.analysis_start_percent);
    {
        std::lock_guard lock(cache.mutex);
        if (const auto found = cache.pictures.find(key); found != cache.pictures.end()) return found->second;
    }
    const auto duration = cache.duration_of(path, cancel);
    if (!duration) return std::nullopt;
    const double edge_skip = std::min(settings.analysis_start_percent / 100.0, 0.4);
    double start = *duration * edge_skip, end = *duration * (1 - edge_skip);
    if (start >= end) {
        start = 0;
        end = *duration;
    }
    constexpr int kFrames = 25;
    const double step = (end - start) / (kFrames - 1);
    std::vector<PictureHash> hashes;
    for (int i = 0; i < kFrames; i++) {
        if (cancel && cancel->load()) return std::nullopt;
        const double at = i == kFrames - 1 ? end : start + step * i; // numpy.linspace(start, end, 25)
        if (const auto frame = extract_frame(path, at, cancel))
            hashes.push_back(picture_hash(frame->rgb, frame->width, frame->height));
    }
    std::optional<std::vector<PictureHash>> result;
    if (hashes.size() > 10) result = std::move(hashes);
    std::lock_guard lock(cache.mutex);
    cache.pictures[key] = result;
    return result;
}

// The lengths of the video's scenes; none when it has no cut, or cannot be read.
std::vector<double> scenes_of(const std::string &path, Cache &cache, const std::atomic<bool> *cancel) {
    {
        std::lock_guard lock(cache.mutex);
        if (const auto found = cache.scenes.find(path); found != cache.scenes.end()) return found->second;
    }
    const auto ffprobe = media::our_program("ffprobe"), ffmpeg = media::our_program("ffmpeg");
    if (!ffprobe || !ffmpeg) return {};
    // the picture's size and the frame rate
    std::string described;
    ProcessOptions probe;
    probe.on_stdout_bytes = [&](std::string_view bytes) { described += bytes; };
    probe.on_stderr_line = [](std::string_view) {};
    probe.cancel = cancel;
    const auto probed = run_process({*ffprobe, "-v", "error", "-select_streams", "v:0", "-show_entries",
                                     "stream=width,height,avg_frame_rate,r_frame_rate", "-of", "json", path},
                                    probe);
    const nlohmann::json info = nlohmann::json::parse(described, nullptr, false);
    if (!probed || !probed->ok() || !info.is_object() || !info.contains("streams") || info["streams"].empty())
        return {};
    const nlohmann::json &stream = info["streams"][0];
    const int width = stream.value("width", 0), height = stream.value("height", 0);
    std::int64_t fps_num = 0, fps_den = 0;
    for (const char *key : {"avg_frame_rate", "r_frame_rate"}) {
        const std::string rate = stream.value(key, std::string());
        const std::size_t slash = rate.find('/');
        if (slash == std::string::npos) continue;
        fps_num = std::atoll(rate.substr(0, slash).c_str());
        fps_den = std::atoll(rate.substr(slash + 1).c_str());
        if (fps_num > 0 && fps_den > 0) break;
    }
    if (width <= 0 || height <= 0 || fps_num <= 0 || fps_den <= 0) return {};

    // every frame as it is decoded, through a pipe
    SceneDetector detector(width, height);
    const std::size_t frame_bytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3;
    std::vector<std::uint8_t> frame;
    frame.reserve(frame_bytes);
    ProcessOptions decode;
    decode.on_stderr_line = [](std::string_view) {};
    decode.cancel = cancel;
    decode.on_stdout_bytes = [&](std::string_view bytes) {
        while (!bytes.empty()) {
            const std::size_t take = std::min(bytes.size(), frame_bytes - frame.size());
            frame.insert(frame.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(take));
            bytes.remove_prefix(take);
            if (frame.size() == frame_bytes) {
                detector.feed(frame);
                frame.clear();
            }
        }
    };
    const auto decoded = run_process({*ffmpeg, "-nostdin", "-v", "error", "-noautorotate", "-i", path, "-map", "0:v:0",
                                      "-f", "rawvideo", "-pix_fmt", "bgr24", "-fps_mode", "passthrough", "-"},
                                     decode);
    if (!decoded || (cancel && cancel->load())) return {};
    std::vector<double> durations = detector.scene_durations(fps_num, fps_den);
    std::lock_guard lock(cache.mutex);
    cache.scenes[path] = durations;
    return durations;
}

// ---- the three ways a run goes ----

struct Run {
    const std::vector<std::string> &references;
    const std::vector<std::string> &remuxes;
    const Settings &settings;
    Cache &cache;
    const Events &events;
    const std::atomic<bool> *cancel;

    bool stopped() const { return cancel && cancel->load(); }
    void progress(const std::string &message, int value) const {
        if (events.progress) events.progress(message, value);
    }
    void matches(const std::string &remux, const std::vector<Match> &list) const {
        if (events.match_list) events.match_list(remux, list);
    }
    void unused(const std::string &ref) const {
        if (events.unused_ref) events.unused_ref(ref);
    }
};

// Each remux file takes the reference it is most like, and a reference taken is out of the running.
void run_correlation(const Run &run) {
    const std::size_t n_refs = run.references.size(), n_remux = run.remuxes.size();
    run.progress(std::format("Analyzing {} reference files...", n_refs), 0);
    std::vector<std::optional<Template>> templates(n_refs);
    std::size_t analysed = 0;
    parallel_for(
        n_refs, run.settings.num_workers, run.cancel,
        [&](std::size_t i) {
            const auto audio = correlation_audio(run.references[i], run.settings, run.cache, run.cancel);
            if (!audio || audio->empty()) return;
            Template made;
            made.times =
                correlation_chunk_times(static_cast<double>(audio->size()) / static_cast<double>(kCorrelationRate));
            if (made.times.empty()) return;
            made.chunks = chunks_at(*audio, made.times, made.count);
            templates[i] = std::move(made);
        },
        [&](std::size_t) {
            analysed++;
            run.progress(std::format("Analyzing reference files: {}/{}", analysed, n_refs),
                         static_cast<int>((static_cast<double>(analysed) / static_cast<double>(n_refs)) * 50));
        });
    if (run.stopped()) return;

    static const std::atomic<bool> never{false};
    Correlator correlator(run.cancel ? *run.cancel : never);
    for (std::size_t i = 0; i < n_remux; i++) {
        if (run.stopped()) break;
        const std::string &remux = run.remuxes[i];
        if (std::none_of(templates.begin(), templates.end(), [](const auto &t) { return t.has_value(); })) {
            run.matches(remux, {});
            continue;
        }
        run.progress(std::format("Matching {} ({}/{})...", py::basename(remux), i + 1, n_remux),
                     50 + static_cast<int>((static_cast<double>(i) / static_cast<double>(n_remux)) * 50));
        const auto audio = correlation_audio(remux, run.settings, run.cache, run.cancel);
        if (!audio) {
            run.matches(remux, {});
            continue;
        }
        float best_score = -1.0f;
        std::optional<std::size_t> best;
        std::string best_info;
        for (std::size_t r = 0; r < n_refs && !run.stopped(); r++) {
            if (!templates[r]) continue;
            std::size_t count = 0;
            const std::vector<float> mine = chunks_at(*audio, templates[r]->times, count);
            const std::size_t pairs = std::min(count, templates[r]->count);
            const auto compared = correlator.compare(templates[r]->chunks.data(), mine.data(), pairs);
            if (!compared) {
                run.progress(std::format("Error: {}", compared.error().text), 0);
                correlator.finish();
                return;
            }
            if (compared->first > best_score) {
                best_score = compared->first;
                best = r;
                best_info = std::format("Delay={:.0f}ms, {} avg score", compared->second,
                                        percent1(static_cast<double>(compared->first)));
            }
        }
        if (run.stopped()) break;
        if (best && best_score >= static_cast<float>(run.settings.threshold)) {
            run.matches(remux, {{run.references[*best], static_cast<double>(best_score), best_info}});
            templates[*best].reset();
        } else {
            run.matches(remux, {});
        }
    }
    correlator.finish();
    if (run.stopped()) return;
    for (std::size_t r = 0; r < n_refs; r++)
        if (templates[r]) run.unused(run.references[r]);
}

// What a mode keeps of one file, and how two of them compare.
using Fingerprint = std::variant<ChromaprintFingerprint, PeakFingerprint, std::vector<float>, std::vector<PictureHash>,
                                 std::vector<double>>;

struct Compared {
    double score = 0;
    std::string info;
};

// Every file gets a fingerprint, then every remux file is held against every reference.
//   failed: what a pair says when one of the two has none (a mode without one leaves such a remux file unmatched).
void run_fingerprints(const Run &run, const std::string &analysing, int analysing_share,
                      const std::function<std::optional<Fingerprint>(const std::string &)> &make,
                      const std::function<Compared(const Fingerprint &, const Fingerprint &)> &compare,
                      const std::string &failed) {
    const std::size_t n_refs = run.references.size(), n_remux = run.remuxes.size(), total = n_refs + n_remux;
    std::vector<std::optional<Fingerprint>> fps(total);
    std::size_t done = 0;
    parallel_for(
        total, run.settings.num_workers, run.cancel,
        [&](std::size_t i) { fps[i] = make(i < n_refs ? run.references[i] : run.remuxes[i - n_refs]); },
        [&](std::size_t) {
            done++;
            run.progress(std::format("{}: {}/{}", analysing, done, total),
                         static_cast<int>((static_cast<double>(done) / static_cast<double>(total)) * analysing_share));
        });
    if (run.stopped()) return;
    run.progress(failed.empty() ? "Comparing fingerprints..." : "Comparing pairs...", analysing_share);

    std::vector<bool> used(n_refs, false);
    const bool any_ref = std::any_of(fps.begin(), fps.begin() + static_cast<std::ptrdiff_t>(n_refs),
                                     [](const auto &f) { return f.has_value(); });
    std::vector<std::size_t> without;
    for (std::size_t m = 0; m < n_remux; m++) {
        if (failed.empty() && (!fps[n_refs + m] || !any_ref)) {
            without.push_back(m);
            continue;
        }
        std::vector<std::pair<Match, std::size_t>> list;
        for (std::size_t r = 0; r < n_refs; r++) {
            if (fps[r] && fps[n_refs + m]) {
                const Compared c = compare(*fps[r], *fps[n_refs + m]);
                list.push_back({{run.references[r], c.score, c.info}, r});
            } else if (!failed.empty()) {
                list.push_back({{run.references[r], 0.0, failed}, r});
            }
        }
        std::stable_sort(list.begin(), list.end(),
                         [](const auto &a, const auto &b) { return a.first.score > b.first.score; });
        if (!list.empty() && list.front().first.score >= run.settings.threshold) used[list.front().second] = true;
        std::vector<Match> sorted;
        for (auto &entry : list) sorted.push_back(std::move(entry.first));
        run.matches(run.remuxes[m], sorted);
    }
    for (const std::size_t m : without) run.matches(run.remuxes[m], {});
    for (std::size_t r = 0; r < n_refs; r++)
        if (!used[r]) run.unused(run.references[r]);
}

} // namespace

void run_matching(const std::vector<std::string> &references, const std::vector<std::string> &remuxes,
                  const Settings &given, Cache &cache, const Events &events, const std::atomic<bool> *cancel) {
    Settings settings = given;
    settings.language = py::lower(settings.language);
    settings.num_workers = std::max(settings.num_workers, 1);
    const Run run{references, remuxes, settings, cache, events, cancel};
    const Mode *mode = find_mode(settings.mode);
    if (!mode) {
        run.progress("Invalid matcher mode", 0);
        return;
    }
    run.progress(std::format("Starting {} matching with {} workers...", mode->id, settings.num_workers), 0);
    const auto as = [](auto value) -> std::optional<Fingerprint> {
        if (!value) return std::nullopt;
        return Fingerprint(std::move(*value));
    };
    if (mode->id == "correlation") {
        run_correlation(run);
    } else if (mode->id == "chromaprint") {
        run_fingerprints(
            run, "Analyzing files", 50,
            [&](const std::string &path) { return as(chromaprint_of(path, settings, cache, cancel)); },
            [](const Fingerprint &a, const Fingerprint &b) {
                return Compared{
                    compare_chromaprint(std::get<ChromaprintFingerprint>(a), std::get<ChromaprintFingerprint>(b)),
                    "offset=0.00s"};
            },
            "");
    } else if (mode->id == "peak_matcher" || mode->id == "invariant_matcher") {
        const PeakKind kind = mode->id == "peak_matcher" ? PeakKind::Peak : PeakKind::Invariant;
        run_fingerprints(
            run, "Analyzing files", 50,
            [&](const std::string &path) { return as(peaks_of(path, kind, settings, cache, cancel)); },
            [](const Fingerprint &a, const Fingerprint &b) {
                return Compared{compare_peaks(std::get<PeakFingerprint>(a), std::get<PeakFingerprint>(b)), ""};
            },
            "");
    } else if (mode->id == "mfcc") {
        run_fingerprints(
            run, "Analyzing files", 90,
            [&](const std::string &path) { return as(mfcc_of(path, settings, cache, cancel)); },
            [](const Fingerprint &a, const Fingerprint &b) {
                return Compared{cosine_similarity(std::get<std::vector<float>>(a), std::get<std::vector<float>>(b)),
                                "MFCC similarity"};
            },
            "Failed to extract MFCC features");
    } else if (mode->id == "phash") {
        run_fingerprints(
            run, "Analyzing files", 90,
            [&](const std::string &path) { return as(pictures_of(path, settings, cache, cancel)); },
            [](const Fingerprint &a, const Fingerprint &b) {
                const auto [score, offset] = compare_picture_hashes(std::get<std::vector<PictureHash>>(a),
                                                                    std::get<std::vector<PictureHash>>(b));
                return Compared{score, std::format("Video pHash, offset={}", offset)};
            },
            "Failed to extract video frames");
    } else {
        run_fingerprints(
            run, "Analyzing files", 90,
            [&](const std::string &path) -> std::optional<Fingerprint> {
                std::vector<double> scenes = scenes_of(path, cache, cancel);
                if (scenes.empty()) return std::nullopt;
                return Fingerprint(std::move(scenes));
            },
            [](const Fingerprint &a, const Fingerprint &b) {
                return Compared{compare_scenes(std::get<std::vector<double>>(a), std::get<std::vector<double>>(b)),
                                "Scene pattern matching"};
            },
            "Failed to detect scenes");
    }
    run.stopped() ? run.progress("Matching stopped", 0) : run.progress("Matching complete", 100);
}

} // namespace rtk::video_renamer
