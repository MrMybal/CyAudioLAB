#include "../common.hpp"
#include "../plugins.hpp"

#include <cydsp/processors/AdaptiveFilter.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <exception>
#include <functional>
#include <future>
#include <thread>

namespace cy::audio::tools {
namespace {

constexpr std::size_t block_frames = 1024;
constexpr int coarse_rate = 4000;
constexpr double coarse_seconds = 30;
constexpr double fine_seconds = 10;
constexpr double warm_up_seconds = 20;
constexpr std::size_t chunk_frames = 1 << 21;    // Fixed processing chunks.
constexpr std::size_t overlap_frames = 1 << 14;  // Cross-fade between consecutive chunks.
// Step factors of the warm-up passes, then of the recorded pass. A large step converges quickly but also tracks
// steady tones of the evidence and notches them out; the recorded pass therefore only follows slow path changes.
constexpr std::array<double, 2> warm_up_steps{1.0, 0.3};
constexpr double tracking_step = 0.1;

// Reference samples on the input timeline: zeros outside the recording.
class Reference {
public:
    explicit Reference(std::vector<float> samples) : samples_(std::move(samples)) {}
    [[nodiscard]] float at(std::int64_t index) const {
        return index >= 0 && index < static_cast<std::int64_t>(samples_.size()) ? samples_[static_cast<std::size_t>(index)] : 0.0F;
    }
    [[nodiscard]] std::vector<float> window(std::int64_t start, std::size_t length) const {
        std::vector<float> result(length);
        for (std::size_t i = 0; i < length; ++i) result[i] = at(start + static_cast<std::int64_t>(i));
        return result;
    }

private:
    std::vector<float> samples_;
};

// Decimation by block averaging: enough for a coarse correlation.
std::vector<float> decimate(std::span<const float> samples, std::size_t factor) {
    if (factor <= 1) return {samples.begin(), samples.end()};
    std::vector<float> result((samples.size() + factor - 1) / factor);
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto begin = i * factor;
        const auto end = std::min(samples.size(), begin + factor);
        double sum = 0;
        for (auto j = begin; j < end; ++j) sum += samples[j];
        result[i] = static_cast<float>(sum / static_cast<double>(factor));
    }
    return result;
}

// Position in the reference of the first input sample, searched within +/- max_offset of the expected one.
std::int64_t locate(std::span<const float> input, const Reference& reference, int rate, std::int64_t expected,
    std::int64_t max_offset, PluginContext& context) {
    if (max_offset <= 0 || input.empty()) return expected;
    const auto factor = static_cast<std::size_t>(std::max(1L, std::lround(static_cast<double>(rate) / coarse_rate)));
    const auto coarse_count = std::min<std::size_t>(input.size(), static_cast<std::size_t>(coarse_seconds * rate));
    const auto start = expected - max_offset;
    const auto window = reference.window(start, coarse_count + 2 * static_cast<std::size_t>(max_offset));
    const auto a = decimate(input.first(coarse_count), factor);
    const auto b = decimate(window, factor);
    const auto coarse_lag = static_cast<std::size_t>(2 * max_offset) / factor + 1;
    const auto coarse = align(a, b, coarse_lag, context);
    context.progress(0.1);
    auto position = std::clamp(start + coarse.lag * static_cast<std::int64_t>(factor), expected - max_offset, expected + max_offset);

    const auto fine_count = std::min<std::size_t>(input.size(), static_cast<std::size_t>(fine_seconds * rate));
    const auto radius = static_cast<std::int64_t>(2 * factor + 2);
    const auto fine_window = reference.window(position - radius, fine_count + 2 * static_cast<std::size_t>(radius));
    const auto fine = align(input.first(fine_count), fine_window, static_cast<std::size_t>(2 * radius), context);
    if (fine.lag >= 0 && fine.lag <= 2 * radius && std::abs(fine.correlation) > 0) position = position - radius + fine.lag;
    context.progress(0.15);
    return position;
}

struct Cancellation {
    std::size_t taps{};
    cydsp::AdaptiveParameters settings;
    std::size_t warm_up{};
    int rate{};
};

// Cancels the aligned reference from desired. aligned holds taps samples of history, then one sample per desired sample.
std::vector<float> cancel(std::span<const float> desired, const std::vector<float>& aligned, const Cancellation& setup,
    PluginContext& context) {
    const auto taps = setup.taps;
    cydsp::AdaptiveFilter<float> filter;
    check(filter.prepare(spec(setup.rate, 1, block_frames), taps, cydsp::AdaptiveAlgorithm::nlms), "Adaptive filter preparation");
    auto frozen = setup.settings;
    frozen.adapt = false;
    std::vector<float> residual(desired.size());
    std::vector<float> predicted(block_frames);
    std::vector<float> discarded(block_frames);
    const std::vector<float> silence(block_frames, 0.0F);
    // Feeds aligned[reference_offset...] against wanted (or silence while priming) and keeps the residual when asked.
    const auto feed = [&](std::size_t reference_offset, const float* wanted, std::size_t count, float* output) {
        for (std::size_t offset = 0; offset < count; offset += block_frames) {
            if ((offset / block_frames) % 16 == 0) context.check();
            const auto length = std::min(block_frames, count - offset);
            const float* reference_data = aligned.data() + reference_offset + offset;
            const float* desired_data = wanted ? wanted + offset : silence.data();
            float* predicted_data = predicted.data();
            float* residual_data = output ? output + offset : discarded.data();
            check(filter.process(cydsp::AudioBlock<const float>(&reference_data, 1, length),
                cydsp::AudioBlock<const float>(&desired_data, 1, length), cydsp::AudioBlock<float>(&predicted_data, 1, length),
                cydsp::AudioBlock<float>(&residual_data, 1, length)), "Adaptive filtering");
        }
    };
    // Refills the history with the reference preceding the first sample, without adapting, then sets the step.
    const auto prime = [&](double step_factor) {
        check(filter.setParameters(frozen), "Adaptive filter settings");
        feed(0, nullptr, taps, nullptr);
        auto adapting = setup.settings;
        adapting.step = setup.settings.step * step_factor;
        check(filter.setParameters(adapting), "Adaptive filter settings");
    };
    // Warm-up passes over the start, then the recorded pass from the adapted coefficients, so that the beginning
    // is cancelled as well as the rest.
    const auto warm_up = std::min(setup.warm_up, desired.size());
    for (const auto factor : warm_up_steps) {
        prime(factor);
        feed(taps, desired.data(), warm_up, nullptr);
    }
    prime(tracking_step);
    feed(taps, desired.data(), desired.size(), residual.data());
    return residual;
}

class WorkerContext final : public PluginContext {
public:
    explicit WorkerContext(const std::atomic<bool>& stop) : stop_(stop) {}
    [[nodiscard]] bool cancelled() const override { return stop_.load(std::memory_order_relaxed); }

private:
    const std::atomic<bool>& stop_;
};

// Runs task(index, context) for every index on several threads. Progress and cancellation stay on the calling thread.
void parallel_for(std::size_t count, const std::function<void(std::size_t, PluginContext&)>& task, PluginContext& context) {
    std::atomic<bool> stop{false};
    std::atomic<std::size_t> next{0};
    std::atomic<std::size_t> finished{0};
    const auto workers = std::min<std::size_t>(count, std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 16));
    std::vector<std::future<void>> tasks;
    for (std::size_t worker = 0; worker < workers; ++worker) {
        tasks.push_back(std::async(std::launch::async, [&] {
            WorkerContext local(stop);
            try {
                for (auto index = next++; index < count && !stop; index = next++) {
                    task(index, local);
                    ++finished;
                }
            } catch (...) {
                stop = true;
                throw;
            }
        }));
    }
    std::exception_ptr failure;
    for (auto& running : tasks) {
        while (running.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {
            if (failure) continue;
            try {
                context.check();
                context.progress(0.15 + 0.85 * static_cast<double>(finished.load()) / static_cast<double>(count));
            } catch (...) {
                stop = true;
                failure = std::current_exception();
            }
        }
        try {
            running.get();
        } catch (...) {
            if (!failure) failure = std::current_exception();
        }
    }
    if (failure) std::rethrow_exception(failure);
}

class ReferenceCancel final : public BasicPlugin {
public:
    ReferenceCancel() : BasicPlugin({.id = "cy.reference_cancel", .version = "1.0.0", .kind = PluginKind::processor,
        .label = "Reference cancellation", .category = "Isolation",
        .summary = "Subtracts a known recording, such as music or a broadcast, with an aligned adaptive filter.",
        .scope = PluginScope::selection,
        .reference = PluginReferenceKind::recording, .requires_reference = true,
        .reference_label = "the reference recording (music or broadcast)",
        .parameters = {
            integer("taps", "Filter length", "taps", 64, 4096, 1024,
                "Length of the adaptive filter: longer filters model more room echo and adapt more slowly."),
            number("step", "Adaptation step", "", 0.01, 1, 0.2,
                "Normalised step of the first warm-up pass; the cancellation pass follows at a tenth of it to spare steady tones."),
            number("max_offset_s", "Search range", "s", 0, 60, 10,
                "Largest time offset between the selection and the same moment in the reference that is searched."),
        }}) {}

    [[nodiscard]] AudioBuffer process(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        auto input = mono(request.input.audio);
        if (rate < 8000) fail(ErrorCode::invalid_argument, "Reference cancellation needs a sample rate of at least 8 kHz");
        if (!request.reference || request.reference->audio.frame_count() == 0 || request.reference->audio.sample_rate <= 0) {
            fail(ErrorCode::invalid_argument, "Reference cancellation needs a reference recording");
        }
        if (input.empty()) return mono_buffer(std::move(input), rate);
        const auto& source = *request.reference;
        auto samples = mono(source.audio);
        auto reference_first = static_cast<double>(source.first_frame);
        if (source.audio.sample_rate != rate) {
            samples = resample(AudioView{samples, source.audio.sample_rate, 1}, rate).interleaved;
            reference_first *= static_cast<double>(rate) / source.audio.sample_rate;
        }
        const Reference reference(std::move(samples));
        context.check();

        const auto& parameters = request.parameters;
        const auto taps = static_cast<std::size_t>(std::lround(parameters.number("taps")));
        const auto expected = static_cast<std::int64_t>(request.input.first_frame) - std::llround(reference_first);
        const auto max_offset = std::llround(parameters.number("max_offset_s") * rate);
        const auto position = locate(input, reference, rate, expected, max_offset, context);
        // The reference is fed slightly ahead so that the direct path sits at tap "lead" and the filter can also model
        // a slightly earlier arrival: input[n] ~ sum w[k] aligned[n - k], with aligned[m] = reference[position + m + lead].
        const auto lead = static_cast<std::int64_t>(std::min<std::size_t>(taps / 4, frames_for(0.002, rate)));
        const Cancellation setup{taps, {.step = parameters.number("step"), .leak = 0,
            .regularization = 1e-7 * static_cast<double>(taps), .coefficientLimit = 100, .adapt = true},
            static_cast<std::size_t>(warm_up_seconds * rate), rate};

        // Long selections are cancelled in fixed chunks on several threads, each with its own warm-up; consecutive
        // chunks overlap and are cross-faded. Chunk limits do not depend on the thread count.
        const auto chunks = (input.size() + chunk_frames - 1) / chunk_frames;
        std::vector<std::vector<float>> results(chunks);
        parallel_for(chunks, [&](std::size_t index, PluginContext& local) {
            const auto begin = index * chunk_frames;
            const auto end = std::min(input.size(), begin + chunk_frames + overlap_frames);
            // The first taps samples only fill the filter history with the reference preceding the chunk.
            const auto aligned = reference.window(
                position + lead - static_cast<std::int64_t>(taps) + static_cast<std::int64_t>(begin), end - begin + taps);
            results[index] = cancel(std::span<const float>(input).subspan(begin, end - begin), aligned, setup, local);
        }, context);
        std::vector<float> residual(input.size());
        for (std::size_t index = 0; index < chunks; ++index) {
            const auto begin = index * chunk_frames;
            const auto& result = results[index];
            for (std::size_t i = 0; i < result.size(); ++i) {
                if (index > 0 && i < overlap_frames) {
                    // Fade in over the tail of the previous chunk.
                    const auto weight = (static_cast<double>(i) + 0.5) / static_cast<double>(overlap_frames);
                    residual[begin + i] = static_cast<float>(residual[begin + i] * (1 - weight) + result[i] * weight);
                } else {
                    residual[begin + i] = result[i];
                }
            }
        }
        context.progress(1);
        return mono_buffer(std::move(residual), rate);
    }
};

} // namespace

std::shared_ptr<const Plugin> make_reference_cancel() {
    return std::make_shared<ReferenceCancel>();
}

} // namespace cy::audio::tools
