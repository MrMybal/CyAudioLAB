#include "../common.hpp"
#include "../plugins.hpp"

#include <cydsp/processors/Restoration.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <future>
#include <thread>

namespace cy::audio::tools {
namespace {

constexpr std::size_t block_frames = 1024;
constexpr std::size_t context_frames = 8;      // Samples on each side of the median window.
constexpr std::size_t chunk_frames = 1 << 20;  // Fixed chunks: the result does not depend on the thread count.

class WorkerContext final : public PluginContext {
public:
    explicit WorkerContext(const std::atomic<bool>& stop) : stop_(stop) {}
    [[nodiscard]] bool cancelled() const override { return stop_.load(std::memory_order_relaxed); }

private:
    const std::atomic<bool>& stop_;
};

// Processes fixed chunks on several threads. process(begin, end, context) returns output samples [begin, end).
// Progress and cancellation are handled on the calling thread only.
using ChunkProcess = std::function<std::vector<float>(std::size_t, std::size_t, PluginContext&)>;
std::vector<float> process_chunks(std::size_t frames, const ChunkProcess& process, PluginContext& context) {
    std::vector<float> output(frames);
    const auto count = (frames + chunk_frames - 1) / chunk_frames;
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
                    const auto begin = index * chunk_frames;
                    const auto end = std::min(frames, begin + chunk_frames);
                    const auto result = process(begin, end, local);
                    std::copy(result.begin(), result.end(), output.begin() + static_cast<std::ptrdiff_t>(begin));
                    ++finished;
                }
            } catch (...) {
                stop = true;
                throw;
            }
        }));
    }
    std::exception_ptr failure;
    for (auto& task : tasks) {
        while (task.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {
            if (failure) continue;
            try {
                context.check();
                context.progress(static_cast<double>(finished.load()) / static_cast<double>(count));
            } catch (...) {
                stop = true;
                failure = std::current_exception();
            }
        }
        try {
            task.get();
        } catch (...) {
            if (!failure) failure = std::current_exception();
        }
    }
    if (failure) std::rethrow_exception(failure);
    return output;
}

class Declick final : public BasicPlugin {
public:
    Declick() : BasicPlugin({.id = "cy.declick", .version = "1.0.0", .kind = PluginKind::processor,
        .label = "Click removal", .category = "Restoration",
        .summary = "Replaces short impulsive outliers by interpolation between their neighbours.",
        .scope = PluginScope::selection,
        .parameters = {
            number("threshold", "Absolute threshold", "", 0.001, 0.5, 0.02,
                "Smallest deviation from the local median, in full-scale units, treated as a click."),
            number("deviation_ratio", "Deviation ratio", "", 2, 20, 6,
                "Deviation from the local median, in multiples of the local spread, above which a sample is a click."),
        }}) {}

    [[nodiscard]] AudioBuffer process(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        const auto samples = mono(request.input.audio);
        if (rate < 8000) fail(ErrorCode::invalid_argument, "Click removal needs a sample rate of at least 8 kHz");
        const cydsp::DeclickParameters settings{.absoluteThreshold = request.parameters.number("threshold"),
            .deviationRatio = request.parameters.number("deviation_ratio")};
        // Each output sample depends only on the 2 * context + 1 input samples around it, so chunks processed with
        // that much context on each side give exactly the result of one continuous pass.
        auto output = process_chunks(samples.size(), [&](std::size_t begin, std::size_t end, PluginContext& local) {
            const auto start = begin >= 2 * context_frames ? begin - 2 * context_frames : 0;
            const auto stop = std::min(samples.size(), end + context_frames);
            cydsp::Declicker<float> declicker;
            check(declicker.prepare(spec(rate, 1, block_frames), context_frames), "Click removal preparation");
            check(declicker.setParameters(settings), "Click removal settings");
            const auto result = run_blocks({std::vector<float>(samples.begin() + static_cast<std::ptrdiff_t>(start),
                                               samples.begin() + static_cast<std::ptrdiff_t>(stop))},
                block_frames, declicker.latencyFrames(),
                [&](cydsp::AudioBlock<const float> in, cydsp::AudioBlock<float> out) { return declicker.process(in, out); }, local);
            return std::vector<float>(result.front().begin() + static_cast<std::ptrdiff_t>(begin - start),
                result.front().begin() + static_cast<std::ptrdiff_t>(end - start));
        }, context);
        context.progress(1);
        return mono_buffer(std::move(output), rate);
    }
};

} // namespace

std::shared_ptr<const Plugin> make_declick() {
    return std::make_shared<Declick>();
}

} // namespace cy::audio::tools
