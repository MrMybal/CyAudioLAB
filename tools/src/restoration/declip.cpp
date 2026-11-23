#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <cmath>

namespace cy::audio::tools {
namespace {

// Slope at index i from the samples before it (second-order backward difference) or after it (forward).
double backward_slope(const std::vector<float>& x, std::size_t i) {
    if (i >= 2) return (3.0 * x[i] - 4.0 * x[i - 1] + x[i - 2]) / 2;
    if (i >= 1) return static_cast<double>(x[i]) - x[i - 1];
    return 0;
}

double forward_slope(const std::vector<float>& x, std::size_t i) {
    if (i + 2 < x.size()) return (-3.0 * x[i] + 4.0 * x[i + 1] - x[i + 2]) / 2;
    if (i + 1 < x.size()) return static_cast<double>(x[i + 1]) - x[i];
    return 0;
}

// Rebuilds samples (before, after) exclusive with a cubic Hermite curve through the neighbours and their slopes.
// The curve never falls below the clipping level (the true waveform exceeded it) and never exceeds cap.
void rebuild(std::vector<float>& x, std::size_t before, std::size_t after, double sign, double level, double cap) {
    const auto span = static_cast<double>(after - before);
    const auto p0 = static_cast<double>(x[before]);
    const auto p1 = static_cast<double>(x[after]);
    const auto m0 = backward_slope(x, before) * span;
    const auto m1 = forward_slope(x, after) * span;
    for (auto i = before + 1; i < after; ++i) {
        const auto t = static_cast<double>(i - before) / span;
        const auto t2 = t * t;
        const auto t3 = t2 * t;
        const auto value = (2 * t3 - 3 * t2 + 1) * p0 + (t3 - 2 * t2 + t) * m0 + (-2 * t3 + 3 * t2) * p1 + (t3 - t2) * m1;
        const auto magnitude = std::clamp(sign * value, std::max(level, sign * static_cast<double>(x[i])), cap);
        x[i] = static_cast<float>(sign * magnitude);
    }
}

class Declip final : public BasicPlugin {
public:
    Declip() : BasicPlugin({.id = "cy.declip", .version = "1.0.0", .kind = PluginKind::processor,
        .label = "Clipping repair", .category = "Restoration",
        .summary = "Redraws short runs of clipped samples with a smooth curve and lowers the level to make room for the peaks.",
        .scope = PluginScope::selection,
        .parameters = {
            number("threshold", "Clipping level", "", 0.5, 1, 0.98,
                "Fraction of the highest absolute sample at or beyond which samples count as clipped."),
            number("max_run_ms", "Longest run", "ms", 0.1, 10, 3,
                "Longest run of clipped samples that is redrawn; longer runs are left unchanged."),
            number("output_gain_db", "Output gain", "dB", -24, 0, -6,
                "Gain applied after the repair so that the restored peaks stay below full scale."),
        }}) {}

    [[nodiscard]] AudioBuffer process(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        auto x = mono(request.input.audio);
        if (rate <= 0) fail(ErrorCode::invalid_argument, "Clipping repair needs a valid sample rate");
        const auto& parameters = request.parameters;
        const auto gain = std::pow(10.0, parameters.number("output_gain_db") / 20);
        double peak = 0;
        for (const auto sample : x) {
            if (std::isfinite(sample)) peak = std::max(peak, std::abs(static_cast<double>(sample)));
        }
        if (peak > 0) {
            const auto level = parameters.number("threshold") * peak;
            const auto cap = std::max(peak, peak / gain);
            const auto max_run = std::max<std::size_t>(1, frames_for(parameters.number("max_run_ms") / 1000, rate));
            const auto clipped = [&](std::size_t i, double sign) { return sign * static_cast<double>(x[i]) >= level; };
            std::size_t i = 0;
            while (i < x.size()) {
                if (i % (1 << 18) == 0) {
                    context.check();
                    context.progress(static_cast<double>(i) / static_cast<double>(x.size()));
                }
                const auto sign = x[i] >= 0 ? 1.0 : -1.0;
                if (!clipped(i, sign)) {
                    ++i;
                    continue;
                }
                auto end = i + 1;
                while (end < x.size() && clipped(end, sign)) ++end;
                const auto length = end - i;
                // A run needs a neighbour on each side, at least two samples, and at most max_run samples.
                if (i > 0 && end < x.size() && length >= 2 && length <= max_run) rebuild(x, i - 1, end, sign, level, cap);
                i = end;
            }
        }
        for (auto& sample : x) sample = static_cast<float>(sample * gain);
        context.progress(1);
        return mono_buffer(std::move(x), rate);
    }
};

} // namespace

std::shared_ptr<const Plugin> make_declip() {
    return std::make_shared<Declip>();
}

} // namespace cy::audio::tools
