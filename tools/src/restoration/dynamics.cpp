#include "../common.hpp"
#include "../plugins.hpp"

#include <cydsp/processors/Dynamics.h>

#include <algorithm>
#include <cmath>

namespace cy::audio::tools {
namespace {

constexpr std::size_t block_frames = 1024;
constexpr double ceiling_db = -1;
constexpr double leveller_window_s = 0.3;   // RMS envelope time constant.
constexpr double leveller_gain_s = 0.5;     // Gain smoothing time constant.
constexpr double leveller_floor_db = -60;   // Below this level the gain is held.
constexpr double leveller_min_gain_db = -40;
constexpr std::size_t control_frames = 64;  // Leveller control rate.

// Automatic gain: slow zero-phase RMS envelope, gain smoothed toward the target, held during silence.
void level(std::vector<float>& samples, int rate, double target_db, double max_gain_db, PluginContext& context) {
    const auto blocks = (samples.size() + control_frames - 1) / control_frames;
    if (!blocks) return;
    std::vector<double> power(blocks, 0.0);
    for (std::size_t b = 0; b < blocks; ++b) {
        const auto begin = b * control_frames;
        const auto end = std::min(samples.size(), begin + control_frames);
        double sum = 0;
        for (auto i = begin; i < end; ++i) sum += static_cast<double>(samples[i]) * samples[i];
        power[b] = sum / static_cast<double>(end - begin);
    }
    context.check();
    // Forward and backward one-pole smoothing: no lag and no pre-ringing of the envelope.
    const auto envelope = std::exp(-static_cast<double>(control_frames) / (leveller_window_s * rate));
    double state = power.front();
    for (auto& value : power) {
        state = value + envelope * (state - value);
        value = state;
    }
    state = power.back();
    for (auto it = power.rbegin(); it != power.rend(); ++it) {
        state = *it + envelope * (state - *it);
        *it = state;
    }
    const auto smoothing = std::exp(-static_cast<double>(control_frames) / (leveller_gain_s * rate));
    std::vector<double> gain_db(blocks, 0.0); // In dB, then linear.
    double gain = 0;
    std::size_t first = blocks;
    for (std::size_t b = 0; b < blocks; ++b) {
        const auto level_db = power_db(power[b]);
        if (level_db >= leveller_floor_db) {
            const auto target = std::clamp(target_db - level_db, leveller_min_gain_db, max_gain_db);
            gain = first < blocks ? target + smoothing * (gain - target) : target;
            first = std::min(first, b);
        }
        gain_db[b] = gain;
    }
    // Before the first audible block, use the first gain.
    if (first < blocks) std::fill(gain_db.begin(), gain_db.begin() + static_cast<std::ptrdiff_t>(first), gain_db[first]);
    for (auto& value : gain_db) value = std::pow(10.0, value / 20);
    context.check();
    for (std::size_t i = 0; i < samples.size(); ++i) {
        // Linear interpolation between block centres.
        const auto position = (static_cast<double>(i) + 0.5) / static_cast<double>(control_frames) - 0.5;
        const auto lower = static_cast<std::size_t>(std::clamp(std::floor(position), 0.0, static_cast<double>(blocks - 1)));
        const auto upper = std::min(lower + 1, blocks - 1);
        const auto fraction = std::clamp(position - static_cast<double>(lower), 0.0, 1.0);
        const auto factor = gain_db[lower] + (gain_db[upper] - gain_db[lower]) * fraction;
        samples[i] = static_cast<float>(samples[i] * factor);
        if (i % (1 << 20) == 0) context.check();
    }
}

std::vector<float> run_dynamics(std::vector<float> samples, int rate, cydsp::DynamicsMode mode,
    const cydsp::DynamicsParameters& parameters, PluginContext& context) {
    cydsp::Dynamics<float> dynamics;
    check(dynamics.prepare(spec(rate, 1, block_frames), mode, 20), "Dynamics preparation");
    check(dynamics.setParameters(parameters), "Dynamics settings");
    auto output = run_blocks({std::move(samples)}, block_frames, dynamics.latencyFrames(),
        [&](cydsp::AudioBlock<const float> in, cydsp::AudioBlock<float> out) { return dynamics.process(in, out); }, context);
    return std::move(output.front());
}

class LevelControl final : public BasicPlugin {
public:
    LevelControl() : BasicPlugin({.id = "cy.dynamics", .version = "1.0.0", .kind = PluginKind::processor,
        .label = "Level control", .category = "Filters",
        .summary = "Evens out the level with a leveller, a compressor or a gate, followed by a peak limiter.",
        .scope = PluginScope::selection,
        .parameters = {
            choice("mode", "Mode",
                {{"leveller", "Leveller (automatic gain)"}, {"compressor", "Compressor"}, {"gate", "Gate"}}, "leveller",
                "Leveller brings speech to a target level; compressor reduces loud passages; gate lowers quiet ones."),
            number("threshold_db", "Threshold", "dBFS", -80, 0, -30,
                "Compressor: level above which the gain falls; gate: level below which the gain falls."),
            number("ratio", "Ratio", ":1", 1, 20, 4,
                "Slope of the compression above the threshold, or of the expansion below it for the gate."),
            number("attack_ms", "Attack", "ms", 0.1, 200, 10, "Time taken by the compressor or gate to react to a rise."),
            number("release_ms", "Release", "ms", 5, 2000, 200, "Time taken by the compressor or gate to recover."),
            number("target_dbfs", "Target level", "dBFS", -40, -6, -20, "Leveller: RMS level the audio is brought to."),
            number("max_gain_db", "Maximum gain", "dB", 0, 40, 24,
                "Leveller: largest amplification, which limits how much quiet noise is raised."),
        }}) {}

    [[nodiscard]] AudioBuffer process(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        auto samples = mono(request.input.audio);
        if (rate < 8000) fail(ErrorCode::invalid_argument, "Level control needs a sample rate of at least 8 kHz");
        if (samples.empty()) return mono_buffer(std::move(samples), rate);
        const auto& parameters = request.parameters;
        const auto& mode = parameters.choice("mode");
        if (mode == "leveller") {
            level(samples, rate, parameters.number("target_dbfs"), parameters.number("max_gain_db"), context);
        } else {
            cydsp::DynamicsParameters settings;
            settings.thresholdDb = parameters.number("threshold_db");
            settings.ratio = parameters.number("ratio");
            settings.attackMs = parameters.number("attack_ms");
            settings.releaseMs = parameters.number("release_ms");
            settings.kneeDb = mode == "compressor" ? 6 : 0;
            settings.detector = mode == "compressor" ? cydsp::DetectorMode::rms : cydsp::DetectorMode::peak;
            samples = run_dynamics(std::move(samples), rate,
                mode == "compressor" ? cydsp::DynamicsMode::compressor : cydsp::DynamicsMode::expander, settings, context);
        }
        context.progress(0.7);
        cydsp::DynamicsParameters limiter;
        limiter.thresholdDb = ceiling_db;
        limiter.ratio = 1000;
        limiter.kneeDb = 0;
        limiter.attackMs = 0;
        limiter.releaseMs = 50;
        limiter.lookAheadMs = 5;
        samples = run_dynamics(std::move(samples), rate, cydsp::DynamicsMode::limiter, limiter, context);
        const auto ceiling = static_cast<float>(std::pow(10.0, ceiling_db / 20));
        for (auto& sample : samples) sample = std::isfinite(sample) ? std::clamp(sample, -ceiling, ceiling) : 0.0F;
        context.progress(1);
        return mono_buffer(std::move(samples), rate);
    }
};

} // namespace

std::shared_ptr<const Plugin> make_dynamics() {
    return std::make_shared<LevelControl>();
}

} // namespace cy::audio::tools
