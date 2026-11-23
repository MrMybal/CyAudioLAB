#include "../common.hpp"
#include "../plugins.hpp"

#include <cydsp/spectral/HarmonicPercussive.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <future>
#include <thread>

namespace cy::audio::tools {
namespace {

constexpr std::size_t block_frames = 1024;
constexpr std::size_t chunk_frames = 1 << 20; // Fixed chunks: the result does not depend on the thread count.

// About 21 ms frames: short enough for transients, long enough to resolve voice harmonics.
std::size_t frame_size(int rate) {
    return std::clamp<std::size_t>(next_power_of_two(static_cast<std::size_t>(0.02 * rate)), 256, 8192);
}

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

class Hpss final : public BasicPlugin {
public:
    Hpss() : BasicPlugin({.id = "cy.hpss", .version = "1.0.0", .kind = PluginKind::processor,
        .label = "Harmonic and percussive separation", .category = "Isolation",
        .summary = "Separates sustained tonal sounds from short impulsive sounds with median-filtered spectral masks.",
        .scope = PluginScope::selection,
        .parameters = {
            choice("output", "Output",
                {{"harmonic", "Sustained sounds (voice, tones)"}, {"percussive", "Short sounds (clicks, impacts)"}}, "harmonic",
                "Which of the two separated parts is returned."),
        }}) {}

    [[nodiscard]] AudioBuffer process(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        auto samples = mono(request.input.audio);
        if (rate < 8000) fail(ErrorCode::invalid_argument, "Harmonic and percussive separation needs a sample rate of at least 8 kHz");
        const auto fft = frame_size(rate);
        if (samples.size() < fft) return mono_buffer(std::move(samples), rate);
        const auto harmonic = request.parameters.choice("output") != "percussive";

        cydsp::HpssConfig config;
        config.stft = {fft, fft / 4, cydsp::WindowType::hann};
        config.temporalFrames = 17;
        config.frequencyBins = 17;
        // Chunks start on the hop grid and carry enough context for the STFT start-up, the median history and the
        // look-ahead, so that their edges match a continuous pass.
        const auto hop = config.stft.hopFrames;
        const auto margin = 2 * fft + (config.temporalFrames + 2) * hop;
        auto output = process_chunks(samples.size(), [&](std::size_t begin, std::size_t end, PluginContext& local) {
            const auto start = begin >= margin ? begin - margin : 0;
            const auto stop = std::min(samples.size(), end + margin);
            cydsp::HarmonicPercussive<float> separator;
            check(separator.prepare(spec(rate, 1, block_frames), config), "Separation preparation");
            std::vector<float> other(block_frames);
            const auto result = run_blocks({std::vector<float>(samples.begin() + static_cast<std::ptrdiff_t>(start),
                                               samples.begin() + static_cast<std::ptrdiff_t>(stop))},
                block_frames, separator.latencyFrames(),
                [&](cydsp::AudioBlock<const float> in, cydsp::AudioBlock<float> out) {
                    float* data = other.data();
                    const cydsp::AudioBlock<float> discarded(&data, 1, in.frames());
                    return harmonic ? separator.process(in, out, discarded) : separator.process(in, discarded, out);
                }, local);
            return std::vector<float>(result.front().begin() + static_cast<std::ptrdiff_t>(begin - start),
                result.front().begin() + static_cast<std::ptrdiff_t>(end - start));
        }, context);
        context.progress(1);
        return mono_buffer(std::move(output), rate);
    }
};

} // namespace

std::shared_ptr<const Plugin> make_hpss() {
    return std::make_shared<Hpss>();
}

} // namespace cy::audio::tools
