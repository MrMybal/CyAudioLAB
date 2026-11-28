#pragma once

#include <cy_audio_lab/analysis.hpp>

#include <cstddef>
#include <stop_token>

namespace cy::audio {

enum class ModelTask { synthetic_speech, synthetic_music, watermark };

struct ModelDescriptor {
    std::string id;
    std::string version;
    ModelTask task{ModelTask::synthetic_speech};
    std::string url;
    std::string sha256;
    std::string license;
    std::uint64_t byte_size{};
};

using DownloadProgress = std::function<void(std::uint64_t downloaded, std::uint64_t total)>;
// A custom transport feeds bytes synchronously into sink and propagates any failure.
using ModelDownloadSink = std::function<void(std::span<const std::byte>)>;
using ModelTransport = std::function<void(std::string_view url, const ModelDownloadSink& sink, std::stop_token)>;

class ModelStore {
public:
    CYAUDIOLAB_API explicit ModelStore(std::filesystem::path directory);

    // Returns a store that prefers this shared file for the given model. The file is verified on use and is read-only.
    [[nodiscard]] CYAUDIOLAB_API ModelStore with_read_only_model(const ModelDescriptor& model, std::filesystem::path path) const;
    [[nodiscard]] CYAUDIOLAB_API std::optional<std::filesystem::path> installed(const ModelDescriptor& model) const;
    [[nodiscard]] CYAUDIOLAB_API std::filesystem::path install(const ModelDescriptor& model,
        const std::filesystem::path& downloaded_file, std::stop_token stop = {}) const;
    [[nodiscard]] CYAUDIOLAB_API std::filesystem::path download(const ModelDescriptor& model,
        const DownloadProgress& progress = {}, std::stop_token stop = {}, const ModelTransport& transport = {}) const;

private:
    struct SharedModel {
        std::string sha256;
        std::filesystem::path path;
    };
    std::filesystem::path directory_;
    std::optional<SharedModel> shared_;
};

enum class ModelAssessment { inconclusive, lower_score, higher_score, watermark_present, watermark_absent };

struct ScoredSegment {
    FrameRange frames;
    double score{};
};

struct ModelResult {
    ModelAssessment assessment{ModelAssessment::inconclusive};
    std::optional<double> score;
    std::vector<ScoredSegment> segments;
    std::vector<std::string> diagnostics;
};

// Backends handle their model's preprocessing, score meaning and thresholds.
using ModelRunner = std::function<ModelResult(const ModelDescriptor&, const std::filesystem::path&,
    AudioView, std::stop_token)>;

struct ModelAnalysis {
    std::string model_id;
    std::string model_version;
    std::string model_sha256;
    ModelTask task{};
    FrameRange frames;
    ChannelSelection channel;
    ModelResult result;
};

[[nodiscard]] CYAUDIOLAB_API ModelAnalysis analyze_with_model(const ModelStore& store,
    const ModelDescriptor& model, AudioView audio, const ModelRunner& runner,
    const Selection& selection = {}, std::stop_token stop = {});

enum class OnnxScoreTransform { probability, sigmoid, softmax };

struct OnnxWaveformOptions {
    int sample_rate{16000};
    std::size_t window_frames{}; // Zero uses the full selection or the model's static input length.
    std::size_t hop_frames{}; // Zero uses the window length.
    std::string output_name;
    std::size_t score_index{};
    OnnxScoreTransform transform{OnnxScoreTransform::probability};
    double lower_threshold{0.3};
    double higher_threshold{0.7};
    bool repeat_short_input{};
    std::size_t minimum_input_frames{};
    double minimum_rms{};
};

[[nodiscard]] CYAUDIOLAB_API bool onnx_available() noexcept;
// Accepts a standalone ONNX graph with one float32 waveform input shaped [samples] or [1, samples].
[[nodiscard]] CYAUDIOLAB_API ModelRunner make_onnx_waveform_runner(OnnxWaveformOptions options = {});

struct SpeechDetectionThresholds {
    double lower{0.2};
    double higher{0.8};
};

struct SpeechDetectionOptions {
    Selection selection{{}, {ChannelMode::average}};
    bool allow_download{true};
    SpeechDetectionThresholds thresholds;
};

// AASIST, using the upstream ASVspoof 2019 LA checkpoint and a pinned ONNX export.
[[nodiscard]] CYAUDIOLAB_API const ModelDescriptor& speech_detector_model();
// Input should contain speech. Higher scores indicate stronger spoof evidence on the model's scale.
[[nodiscard]] CYAUDIOLAB_API ModelAnalysis detect_synthetic_speech(const ModelStore& store, AudioView audio,
    const SpeechDetectionOptions& options = {}, const DownloadProgress& progress = {}, std::stop_token stop = {});

} // namespace cy::audio
