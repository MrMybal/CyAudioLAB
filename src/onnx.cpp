#include "model_scoring.hpp"
#include "operation_control.hpp"

#ifdef CYAUDIOLAB_ONNX
#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <mutex>

namespace cy::audio {
namespace {

struct Session {
    Ort::Session runtime;
    std::string input;
    std::string output;
    std::size_t rank{};
    std::size_t fixed_frames{};

    Session(const std::filesystem::path& path, const OnnxWaveformOptions& config)
        : runtime(environment(), path.c_str(), Ort::SessionOptions{}) {
        if (runtime.GetInputCount() != 1 || runtime.GetOutputCount() == 0) {
            throw Error(ErrorCode::unsupported, "ONNX waveform backend requires one input and a score output");
        }
        Ort::AllocatorWithDefaultOptions allocator;
        input = runtime.GetInputNameAllocated(0, allocator).get();
        if (!config.output_name.empty()) {
            output = config.output_name;
        } else if (runtime.GetOutputCount() == 1) {
            output = runtime.GetOutputNameAllocated(0, allocator).get();
        } else {
            throw Error(ErrorCode::invalid_argument, "Select the ONNX score output by name");
        }
        const auto type = runtime.GetInputTypeInfo(0);
        if (type.GetONNXType() != ONNX_TYPE_TENSOR) throw Error(ErrorCode::unsupported, "Expected a tensor waveform input");
        const auto tensor = type.GetTensorTypeAndShapeInfo();
        const auto shape = tensor.GetShape();
        rank = shape.size();
        if (tensor.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || (rank != 1 && rank != 2)
            || (rank == 2 && shape[0] != 1 && shape[0] != -1)) {
            throw Error(ErrorCode::unsupported, "ONNX model input must be float32 [samples] or [1, samples]");
        }
        if (shape.back() > 0) {
            if (static_cast<std::uint64_t>(shape.back()) > std::numeric_limits<std::size_t>::max()) {
                throw Error(ErrorCode::unsupported, "ONNX waveform input exceeds addressable size");
            }
            fixed_frames = static_cast<std::size_t>(shape.back());
        }
    }

    static const Ort::Env& environment() {
        static const Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "CyAudioLab");
        return env;
    }
};

struct SessionCache {
    std::mutex mutex;
    std::filesystem::path path;
    std::shared_ptr<Session> session;

    std::shared_ptr<Session> get(const std::filesystem::path& model, const OnnxWaveformOptions& config) {
        std::lock_guard lock(mutex);
        if (!session || model != path) {
            auto replacement = std::make_shared<Session>(model, config);
            path = model;
            session = std::move(replacement);
        }
        return session;
    }
};

double evaluate(Session& session, std::span<float> input, const OnnxWaveformOptions& config,
    Ort::RunOptions& run_options) {
    const std::array<std::int64_t, 2> shape{1, static_cast<std::int64_t>(input.size())};
    const auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const auto value = Ort::Value::CreateTensor<float>(memory, input.data(), input.size(),
        shape.data() + (2 - session.rank), session.rank);
    const char* input_names[]{session.input.c_str()};
    const char* output_names[]{session.output.c_str()};
    const auto outputs = session.runtime.Run(run_options, input_names, &value, 1, output_names, 1);
    if (!outputs.front().IsTensor()) throw Error(ErrorCode::unsupported, "Expected an ONNX score tensor");
    const auto tensor = outputs.front().GetTensorTypeAndShapeInfo();
    const auto size = tensor.GetElementCount();
    if (tensor.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || config.score_index >= size) {
        throw Error(ErrorCode::unsupported, "ONNX score output or index is unsupported");
    }
    const std::span scores(outputs.front().GetTensorData<float>(), size);
    if (!std::ranges::all_of(scores, [](float value) { return std::isfinite(value); })) {
        throw Error(ErrorCode::format, "ONNX model returned a non-finite score");
    }
    const double selected = scores[config.score_index];
    if (config.transform == OnnxScoreTransform::sigmoid) return 1 / (1 + std::exp(-selected));
    if (config.transform == OnnxScoreTransform::softmax) {
        const double maximum = *std::ranges::max_element(scores);
        double sum = 0;
        for (const auto score : scores) sum += std::exp(score - maximum);
        return std::exp(selected - maximum) / sum;
    }
    if (selected < 0 || selected > 1) throw Error(ErrorCode::format, "ONNX probability outside [0, 1]");
    return selected;
}

} // namespace

bool onnx_available() noexcept { return true; }

std::string detail::onnx_runtime_version() { return Ort::GetVersionString(); }

ModelRunner make_onnx_waveform_runner(OnnxWaveformOptions config) {
    if (config.sample_rate <= 0 || !detail::valid_model_thresholds(config.lower_threshold, config.higher_threshold)
        || (config.window_frames && config.hop_frames > config.window_frames)
        || (config.window_frames && config.minimum_input_frames > config.window_frames)
        || !std::isfinite(config.minimum_rms) || config.minimum_rms < 0
        || config.transform < OnnxScoreTransform::probability || config.transform > OnnxScoreTransform::softmax) {
        throw Error(ErrorCode::invalid_argument, "Invalid ONNX waveform settings");
    }
    auto cache = std::make_shared<SessionCache>();
    return [config = std::move(config), cache = std::move(cache)](const ModelDescriptor& model,
        const std::filesystem::path& path, AudioView audio, std::stop_token stop) {
        const detail::OperationStop control(stop);
        stop = control.token();
        try {
            if (stop.stop_requested()) throw Error(ErrorCode::cancelled, "ONNX inference cancelled");
            if (audio.channels != 1) throw Error(ErrorCode::invalid_argument, "ONNX inference requires mono audio");
            auto samples = resample(audio, config.sample_rate);
            auto session = cache->get(path, config);
            const auto frames = samples.interleaved.size();
            const auto length = config.window_frames ? config.window_frames
                : (session->fixed_frames ? session->fixed_frames : frames);
            if (session->fixed_frames && length != session->fixed_frames) {
                throw Error(ErrorCode::invalid_argument, "ONNX window disagrees with the model's static input length");
            }
            if (session->fixed_frames && config.minimum_input_frames > length) {
                throw Error(ErrorCode::invalid_argument, "Minimum input exceeds the model's static input length");
            }
            ModelResult result;
            if (!length || !frames || (length > frames && !config.repeat_short_input) || frames < config.minimum_input_frames) {
                result.diagnostics.emplace_back("Selection is shorter than the model window");
                return result;
            }
            const auto hop = config.hop_frames ? config.hop_frames : length;
            if (hop > length) throw Error(ErrorCode::invalid_argument, "ONNX hop exceeds its window");
            const auto source_length = std::min(length, frames);
            const auto last_start = frames - source_length;
            std::vector<float> repeated;
            if (source_length < length) {
                repeated.resize(length);
                for (std::size_t i = 0; i < length; ++i) repeated[i] = samples.interleaved[i % source_length];
            }

            const auto original_frame = [&](std::size_t frame) {
                const auto position = std::round(static_cast<long double>(frame) * audio.sample_rate / config.sample_rate);
                return static_cast<std::uint64_t>(std::min(position, static_cast<long double>(audio.frame_count())));
            };
            Ort::RunOptions run_options;
            const std::stop_callback cancel_run(stop, [&]() noexcept {
                const auto& api = Ort::GetApi();
                if (auto* failure = api.RunOptionsSetTerminate(run_options)) api.ReleaseStatus(failure);
            });
            std::optional<double> maximum;
            const auto total = 1 + last_start / hop + (last_start % hop != 0);
            detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::windows, total);
            std::size_t completed = 0;
            for (std::size_t start = 0;;) {
                if (stop.stop_requested()) throw Error(ErrorCode::cancelled, "ONNX inference cancelled");
                const auto segment = std::span(samples.interleaved).subspan(start, source_length);
                double energy = 0;
                if (config.minimum_rms > 0) {
                    for (double value : segment) energy += value * value;
                }
                const auto mean_square = energy / static_cast<double>(source_length);
                if (mean_square >= config.minimum_rms * config.minimum_rms) {
                    const auto model_input = repeated.empty() ? segment : std::span(repeated);
                    const double score = evaluate(*session, model_input, config, run_options);
                    const FrameRange range{original_frame(start), original_frame(start + source_length)};
                    if (range.begin < range.end) result.segments.push_back({range, score});
                    if (!maximum || score > *maximum) maximum = score;
                }
                progress.update(++completed);
                if (start == last_start) break;
                start += std::min(hop, last_start - start);
            }
            progress.finish(completed);
            if (!maximum) {
                result.diagnostics.emplace_back("Every model window is below the minimum signal level");
                return result;
            }
            result.score = maximum;
            result.assessment = detail::assess_model_score(model.task, *maximum, config.lower_threshold, config.higher_threshold);
            return result;
        } catch (const Ort::Exception& error) {
            if (stop.stop_requested()) throw Error(ErrorCode::cancelled, "ONNX inference cancelled");
            throw Error(ErrorCode::format, "ONNX inference failed: " + std::string(error.what()));
        }
    };
}

} // namespace cy::audio

#else

namespace cy::audio {

bool onnx_available() noexcept { return false; }

std::string detail::onnx_runtime_version() {
    throw Error(ErrorCode::unsupported, "This build does not include ONNX Runtime");
}

ModelRunner make_onnx_waveform_runner(OnnxWaveformOptions) {
    throw Error(ErrorCode::unsupported, "This build does not include ONNX Runtime");
}

} // namespace cy::audio

#endif
