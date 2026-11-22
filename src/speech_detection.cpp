#include "model_scoring.hpp"

#include <algorithm>

namespace cy::audio {
namespace {

constexpr int sample_rate = 16000;
constexpr std::size_t window_frames = 64600;
constexpr double minimum_rms = 0.001;

const ModelRunner& speech_runner() {
    static const auto runner = make_onnx_waveform_runner({
        .sample_rate = sample_rate,
        .window_frames = window_frames,
        .hop_frames = window_frames / 2,
        .output_name = "logits",
        .score_index = 0,
        .transform = OnnxScoreTransform::softmax,
        .repeat_short_input = true,
        .minimum_input_frames = sample_rate,
        .minimum_rms = minimum_rms,
    });
    return runner;
}

} // namespace

const ModelDescriptor& speech_detector_model() {
    static const ModelDescriptor descriptor{
        "aasist-asvspoof2019-la",
        "16774d458d86d2a021ae31646c1bf66a5331b53e",
        ModelTask::synthetic_speech,
        "https://huggingface.co/SpeechAntiSpoofingBenchmarks/AASIST/resolve/"
        "16774d458d86d2a021ae31646c1bf66a5331b53e/aasist.onnx?download=true",
        "130e536266b7c537f9a13029e1612a9f392fd1cc827783683b6d1c062a3db5e1",
        "MIT",
        1615195,
    };
    return descriptor;
}

ModelAnalysis detect_synthetic_speech(const ModelStore& store, AudioView audio,
    const SpeechDetectionOptions& options, const DownloadProgress& progress, std::stop_token stop) {
    if (stop.stop_requested()) throw Error(ErrorCode::cancelled, "Speech detection cancelled");
    const auto [lower, higher] = options.thresholds;
    if (!detail::valid_model_thresholds(lower, higher)) throw Error(ErrorCode::invalid_argument, "Invalid speech detection thresholds");
    const auto& model = speech_detector_model();
    const auto stats = measure(audio, options.selection);
    if (stats.frames < static_cast<std::uint64_t>(audio.sample_rate) || stats.rms < minimum_rms) {
        const auto frames = options.selection.frames.value_or(FrameRange{0, audio.frame_count()});
        const auto message = stats.frames < static_cast<std::uint64_t>(audio.sample_rate)
            ? "Speech detection requires at least one second of audio"
            : "Selection is below the minimum signal level for speech detection";
        return {model.id, model.version, model.sha256, model.task, frames, options.selection.channel,
            {ModelAssessment::inconclusive, {}, {}, {message}}};
    }
    if (!onnx_available()) throw Error(ErrorCode::unsupported, "Speech detection requires a build with ONNX Runtime enabled");
    if (options.allow_download) static_cast<void>(store.download(model, progress, stop));
    auto analysis = analyze_with_model(store, model, audio, speech_runner(), options.selection, stop);
    auto& result = analysis.result;
    if (result.score) result.assessment = detail::assess_model_score(model.task, *result.score, lower, higher);
    if (result.assessment == ModelAssessment::higher_score
        && std::ranges::any_of(result.segments, [lower](const ScoredSegment& window) { return window.score <= lower; })) {
        result.assessment = ModelAssessment::inconclusive;
        result.diagnostics.emplace_back("Speech windows disagree; inspect their individual scores");
    }
    return analysis;
}

} // namespace cy::audio
