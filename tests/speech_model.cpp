#include <cy_audio_lab/cy_audio_lab.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <numbers>

using namespace cy::audio;

namespace {

AudioBuffer test_signal() {
    AudioBuffer audio{std::vector<float>(32000), 16000, 1};
    for (std::size_t i = 0; i < audio.interleaved.size(); ++i) {
        const double time = static_cast<double>(i) / audio.sample_rate;
        audio.interleaved[i] = static_cast<float>(0.15 * std::sin(2 * std::numbers::pi * 233 * time));
    }
    return audio;
}

void check_result(const ModelAnalysis& analysis, AudioView audio) {
    if (!analysis.result.score || !std::isfinite(*analysis.result.score) || *analysis.result.score < 0
        || *analysis.result.score > 1 || analysis.result.segments.empty()) {
        throw std::runtime_error("No finite score from the pinned AASIST model");
    }
    for (const auto& segment : analysis.result.segments) {
        if (segment.frames.begin >= segment.frames.end || segment.frames.end > audio.frame_count()) {
            throw std::runtime_error("AASIST produced a segment outside the source timeline");
        }
    }
    if (*analysis.result.score >= 0.8 && std::ranges::any_of(analysis.result.segments,
        [](const auto& segment) { return segment.score <= 0.2; })
        && analysis.result.assessment != ModelAssessment::inconclusive) {
        throw std::runtime_error("Contradictory speech windows should produce an inconclusive assessment");
    }
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2) throw std::runtime_error("Provide a model-cache parent and optionally audio files");
        const auto folder = std::filesystem::path(argv[1])
            / ("speech-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        const ModelStore store(folder);
        const auto& model = speech_detector_model();
        if (store.installed(model)) throw std::runtime_error("Expected an empty model cache");
        const auto input = argc > 2 ? decode(argv[2]).audio : test_signal();
        std::uint64_t received = 0;
        const auto downloaded = detect_synthetic_speech(store, input.view(), {}, [&](auto bytes, auto total) {
            if (bytes <= received || total != model.byte_size) throw std::runtime_error("Invalid model download progress");
            received = bytes;
        });
        check_result(downloaded, input.view());
        if (received != model.byte_size || !store.installed(model)) throw std::runtime_error("AASIST artifact not installed");
        std::cout << "Downloaded " << received << " bytes and verified " << model.sha256 << '\n';
        std::cout << (argc > 2 ? argv[2] : "Inference smoke signal") << " score " << *downloaded.result.score << '\n';
        const auto cached = detect_synthetic_speech(store, input.view(), {}, [](auto, auto) {
            throw std::runtime_error("Cache hit unexpectedly transferred model bytes");
        });
        check_result(cached, input.view());
        if (std::abs(*cached.result.score - *downloaded.result.score) > 1e-5) {
            throw std::runtime_error("Cached inference result differs");
        }
        SpeechDetectionOptions offline;
        offline.allow_download = false;
        for (int i = 3; i < argc; ++i) {
            const auto other = decode(argv[i]);
            const auto result = detect_synthetic_speech(store, other.audio.view(), offline);
            check_result(result, other.audio.view());
            std::cout << argv[i] << " score " << *result.result.score << '\n';
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
