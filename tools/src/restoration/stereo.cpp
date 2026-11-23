#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <cmath>

namespace cy::audio::tools {
namespace {

constexpr double alignment_seconds = 30;

class Stereo final : public BasicPlugin {
public:
    Stereo() : BasicPlugin({.id = "cy.stereo", .version = "1.0.0", .kind = PluginKind::processor,
        .label = "Channel tools", .category = "Channels",
        .summary = "Extracts one channel, the mid or side signal, or a mid signal of time-aligned channels.",
        .scope = PluginScope::selection, .multichannel = true,
        .parameters = {
            choice("mode", "Output",
                {{"left", "Left"}, {"right", "Right"}, {"mid", "Mid (left + right)"}, {"side", "Side (left - right)"},
                    {"aligned_mid", "Mid with aligned channels"}},
                "mid", "Signal derived from the first two channels."),
            number("max_lag_ms", "Maximum lag", "ms", 0, 50, 10,
                "Mid with aligned channels: largest delay between the channels that is searched and corrected."),
        }}) {}

    [[nodiscard]] AudioBuffer process(const PluginRequest& request, PluginContext& context) const override {
        const auto& audio = request.input.audio;
        const auto rate = audio.sample_rate;
        if (audio.channels < 2) return mono_buffer(mono(audio), rate);
        const auto channels = planar(audio);
        const auto& left = channels[0];
        const auto& right = channels[1];
        const auto frames = left.size();
        const auto& mode = request.parameters.choice("mode");
        std::vector<float> output(frames);
        if (mode == "left") {
            output = left;
        } else if (mode == "right") {
            output = right;
        } else if (mode == "side") {
            for (std::size_t i = 0; i < frames; ++i) output[i] = 0.5F * (left[i] - right[i]);
        } else if (mode == "aligned_mid") {
            const auto max_lag = static_cast<std::size_t>(std::llround(request.parameters.number("max_lag_ms") / 1000 * rate));
            const auto count = std::min<std::size_t>(frames, static_cast<std::size_t>(alignment_seconds * rate));
            const auto lag = max_lag > 0 && count > 0
                ? align(std::span(left).first(count), std::span(right).first(count), std::min(max_lag, count), context).lag
                : 0;
            context.progress(0.5);
            // right[n + lag] matches left[n]. Where the shifted right channel is missing, the left channel stands alone.
            for (std::size_t i = 0; i < frames; ++i) {
                const auto source = static_cast<std::int64_t>(i) + lag;
                output[i] = source >= 0 && source < static_cast<std::int64_t>(frames)
                    ? 0.5F * (left[i] + right[static_cast<std::size_t>(source)]) : left[i];
            }
        } else {
            for (std::size_t i = 0; i < frames; ++i) output[i] = 0.5F * (left[i] + right[i]);
        }
        context.progress(1);
        return mono_buffer(std::move(output), rate);
    }
};

} // namespace

std::shared_ptr<const Plugin> make_stereo() {
    return std::make_shared<Stereo>();
}

} // namespace cy::audio::tools
