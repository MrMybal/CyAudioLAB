#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cy::audio::tools {
namespace {

// Power of two nearest to 40 ms.
std::size_t frame_size(int rate) {
    const auto target = 0.04 * rate;
    auto size = next_power_of_two(static_cast<std::size_t>(std::ceil(target)));
    if (size > 2 && static_cast<double>(size) - target > target - static_cast<double>(size / 2)) size /= 2;
    return std::clamp<std::size_t>(size, 64, 16384);
}

// 1 inside [begin, end], a raised-cosine fall over feather outside, 0 beyond.
double edge(double value, double begin, double end, double feather) {
    if (value >= begin && value <= end) return 1;
    const auto distance = value < begin ? begin - value : value - end;
    if (feather <= 0 || distance >= feather) return 0;
    return 0.5 * (1 + std::cos(std::numbers::pi * distance / feather));
}

class SpectralRegion final : public BasicPlugin {
public:
    SpectralRegion() : BasicPlugin({.id = "cy.spectral_region", .version = "1.0.0", .kind = PluginKind::processor,
        .label = "Spectral selection", .category = "Isolation",
        .summary = "Keeps or removes the time-frequency regions drawn on the spectrogram, with soft edges.",
        .scope = PluginScope::selection, .uses_regions = true, .requires_regions = true,
        .parameters = {
            choice("mode", "Action", {{"keep", "Keep only the regions"}, {"remove", "Remove the regions"}}, "keep",
                "Whether the regions are isolated or taken out."),
            number("attenuation_db", "Attenuation", "dB", 6, 100, 60, "Attenuation of the removed part."),
            number("feather_hz", "Frequency edge", "Hz", 0, 1000, 50, "Width of the soft transition at the region frequency limits."),
            number("feather_ms", "Time edge", "ms", 0, 500, 20, "Width of the soft transition at the region start and end."),
        }}) {}

    [[nodiscard]] AudioBuffer process(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        auto samples = mono(request.input.audio);
        if (rate <= 0) fail(ErrorCode::invalid_argument, "Spectral selection needs a valid sample rate");
        if (request.regions.empty()) fail(ErrorCode::invalid_argument, "Spectral selection needs at least one region");
        for (const auto& region : request.regions) {
            if (region.frames.end <= region.frames.begin || !(region.band.high_hz > region.band.low_hz)
                || !std::isfinite(region.band.low_hz) || !std::isfinite(region.band.high_hz)) {
                fail(ErrorCode::invalid_argument, "A spectral region has an empty time range or frequency band");
            }
        }
        if (samples.empty()) return mono_buffer(std::move(samples), rate);
        const auto& parameters = request.parameters;
        const auto keep = parameters.choice("mode") == "keep";
        const auto attenuation = std::pow(10.0, -parameters.number("attenuation_db") / 20);
        const auto feather_hz = parameters.number("feather_hz");
        const auto feather_frames = parameters.number("feather_ms") / 1000 * rate;
        const auto fft = frame_size(rate);
        const auto hop = fft / 4;
        const auto bin_hz = static_cast<double>(rate) / static_cast<double>(fft);
        const auto first = static_cast<double>(request.input.first_frame);

        std::vector<double> mask;
        std::vector<std::pair<double, const TimeFrequencyRegion*>> active;
        stft_edit(samples, fft, hop, [&](std::size_t, std::uint64_t centre, std::span<std::complex<float>> bins) {
            const auto time = first + static_cast<double>(centre);
            active.clear();
            for (const auto& region : request.regions) {
                const auto weight = edge(time, static_cast<double>(region.frames.begin), static_cast<double>(region.frames.end) - 1,
                    feather_frames);
                if (weight > 0) active.emplace_back(weight, &region);
            }
            if (active.empty()) {
                if (keep) {
                    for (auto& bin : bins) bin *= static_cast<float>(attenuation);
                }
                return;
            }
            mask.assign(bins.size(), 0.0);
            for (const auto& [weight, region] : active) {
                for (std::size_t k = 0; k < bins.size(); ++k) {
                    const auto value = weight * edge(static_cast<double>(k) * bin_hz, region->band.low_hz, region->band.high_hz, feather_hz);
                    mask[k] = std::max(mask[k], value);
                }
            }
            for (std::size_t k = 0; k < bins.size(); ++k) {
                const auto gain = keep ? mask[k] + (1 - mask[k]) * attenuation : 1 - mask[k] * (1 - attenuation);
                bins[k] *= static_cast<float>(gain);
            }
        }, context);
        context.progress(1);
        return mono_buffer(std::move(samples), rate);
    }
};

} // namespace

std::shared_ptr<const Plugin> make_spectral_region() {
    return std::make_shared<SpectralRegion>();
}

} // namespace cy::audio::tools
