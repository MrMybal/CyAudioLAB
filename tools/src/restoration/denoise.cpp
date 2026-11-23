#include "../common.hpp"
#include "../plugins.hpp"

#include <cydsp/processors/Restoration.h>
#include <cydsp/spectral/Stft.h>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace cy::audio::tools {
namespace {

constexpr std::size_t block_frames = 1024;
// The profile is twice the mean noise power per bin: a noise-only bin stays below it in about 86 % of the frames,
// so that strength 1 removes the noise floor instead of only its average.
constexpr double profile_margin = 2;

// Analysis frame size of about 40 ms, a power of two.
std::size_t frame_size(int rate) {
    return std::clamp<std::size_t>(next_power_of_two(static_cast<std::size_t>(0.03 * rate)), 256, 8192);
}

// Mean noise power per bin, measured with the same STFT as the denoiser so that the scaling matches.
struct ProfileAccumulator {
    std::vector<double> sum;
    std::vector<char> take; // Frames to average; index k analyses samples [(k + 1) hop - fft, (k + 1) hop).
    std::size_t frame{};
    std::size_t used{};

    static void callback(void* raw, std::size_t, std::span<std::complex<float>> bins) noexcept {
        auto& self = *static_cast<ProfileAccumulator*>(raw);
        const auto index = self.frame++;
        if (index >= self.take.size() || !self.take[index]) return;
        for (std::size_t k = 0; k < bins.size() && k < self.sum.size(); ++k) {
            self.sum[k] += std::norm(std::complex<double>(bins[k]));
        }
        ++self.used;
    }
};

std::vector<double> measure_profile(std::span<const float> samples, int rate, std::size_t fft, std::size_t hop,
    std::vector<char> take, PluginContext& context) {
    cydsp::Stft<float> stft;
    check(stft.prepare(spec(rate, 1, block_frames), {fft, hop, cydsp::WindowType::hann}), "Noise analysis preparation");
    ProfileAccumulator accumulator;
    accumulator.sum.assign(stft.bins(), 0.0);
    accumulator.take = std::move(take);
    stft.setProcessor(&ProfileAccumulator::callback, &accumulator);
    std::vector<float> scratch(block_frames);
    float* out = scratch.data();
    for (std::size_t position = 0; position < samples.size(); position += block_frames) {
        if ((position / block_frames) % 64 == 0) context.check();
        const auto length = std::min(block_frames, samples.size() - position);
        const float* in = samples.data() + position;
        check(stft.process(cydsp::AudioBlock<const float>(&in, 1, length), cydsp::AudioBlock<float>(&out, 1, length)),
            "Noise analysis");
    }
    if (!accumulator.used) return {};
    for (auto& value : accumulator.sum) value /= static_cast<double>(accumulator.used);
    return accumulator.sum;
}

std::size_t frame_count(std::size_t samples, std::size_t hop) {
    return samples / hop;
}

// Every complete frame of a noise sample.
std::vector<char> complete_frames(std::size_t samples, std::size_t fft, std::size_t hop) {
    std::vector<char> take(frame_count(samples, hop), 0);
    for (std::size_t k = 0; k < take.size(); ++k) take[k] = (k + 1) * hop >= fft ? 1 : 0;
    return take;
}

// The quietest tenth of the complete frames, at least half a second of hops when available.
std::vector<char> quietest_frames(std::span<const float> samples, int rate, std::size_t fft, std::size_t hop) {
    const auto frames = frame_count(samples.size(), hop);
    std::vector<double> hops(frames, 0.0); // Energy of each hop of samples.
    for (std::size_t k = 0; k < frames; ++k) {
        double sum = 0;
        for (std::size_t i = k * hop; i < (k + 1) * hop; ++i) sum += static_cast<double>(samples[i]) * samples[i];
        hops[k] = sum;
    }
    const auto per_frame = fft / hop;
    std::vector<std::pair<double, std::size_t>> energies;
    for (std::size_t k = 0; k < frames; ++k) {
        if ((k + 1) * hop < fft) continue;
        double sum = 0;
        for (std::size_t j = k + 1 - per_frame; j <= k; ++j) sum += hops[j];
        energies.emplace_back(sum, k);
    }
    std::vector<char> take(frames, 0);
    if (energies.empty()) return take;
    const auto minimum = static_cast<std::size_t>(std::ceil(0.5 * rate / static_cast<double>(hop)));
    const auto tenth = static_cast<std::size_t>(std::ceil(0.1 * static_cast<double>(energies.size())));
    const auto count = std::min(energies.size(), std::max(tenth, minimum));
    std::nth_element(energies.begin(), energies.begin() + static_cast<std::ptrdiff_t>(count - 1), energies.end());
    for (std::size_t i = 0; i < count; ++i) take[energies[i].second] = 1;
    return take;
}

class Denoise final : public BasicPlugin {
public:
    Denoise() : BasicPlugin({.id = "cy.denoise", .version = "1.0.0", .kind = PluginKind::processor,
        .label = "Noise reduction", .category = "Restoration",
        .summary = "Reduces steady background noise by spectral subtraction with a measured noise profile.",
        .scope = PluginScope::selection,
        .reference = PluginReferenceKind::noise_sample,
        .reference_label = "a passage that contains only the background noise",
        .parameters = {
            number("reduction_db", "Reduction", "dB", 3, 40, 18, "Largest attenuation applied to noise-dominated bins."),
            number("strength", "Strength", "", 0.5, 3, 1,
                "Multiplier of the noise profile: higher values remove more noise and more signal."),
            number("smoothing_ms", "Smoothing", "ms", 0, 200, 30,
                "Time smoothing of the gains, which limits musical noise."),
        }}) {}

    [[nodiscard]] AudioBuffer process(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        auto samples = mono(request.input.audio);
        if (rate < 8000) fail(ErrorCode::invalid_argument, "Noise reduction needs a sample rate of at least 8 kHz");
        const auto fft = frame_size(rate);
        const auto hop = fft / 4;
        if (samples.size() < fft) return mono_buffer(std::move(samples), rate);

        std::vector<double> profile;
        if (request.reference && request.reference->audio.frame_count() > 0) {
            auto noise = mono(request.reference->audio);
            if (request.reference->audio.sample_rate != rate) {
                noise = resample(AudioView{noise, request.reference->audio.sample_rate, 1}, rate).interleaved;
            }
            if (noise.size() >= fft + hop) profile = measure_profile(noise, rate, fft, hop, complete_frames(noise.size(), fft, hop), context);
        }
        if (profile.empty()) profile = measure_profile(samples, rate, fft, hop, quietest_frames(samples, rate, fft, hop), context);
        if (profile.empty()) return mono_buffer(std::move(samples), rate);
        for (auto& value : profile) value = std::isfinite(value) ? std::clamp(value * profile_margin, 0.0, 1e200) : 0.0;
        context.progress(0.2);

        cydsp::SpectralDenoiser<float> denoiser;
        check(denoiser.prepare(spec(rate, 1, block_frames), {fft, hop, cydsp::WindowType::hann}), "Noise reduction preparation");
        check(denoiser.setParameters({.reductionDb = request.parameters.number("reduction_db"),
            .strength = request.parameters.number("strength"), .smoothingMs = request.parameters.number("smoothing_ms")}),
            "Noise reduction settings");
        check(denoiser.setNoiseProfile(profile), "Noise profile");
        auto output = run_blocks({std::move(samples)}, block_frames, denoiser.latencyFrames(),
            [&](cydsp::AudioBlock<const float> in, cydsp::AudioBlock<float> out) { return denoiser.process(in, out); }, context);
        context.progress(1);
        return mono_buffer(std::move(output.front()), rate);
    }
};

} // namespace

std::shared_ptr<const Plugin> make_denoise() {
    return std::make_shared<Denoise>();
}

} // namespace cy::audio::tools
