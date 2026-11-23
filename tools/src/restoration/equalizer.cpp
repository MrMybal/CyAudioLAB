#include "../common.hpp"
#include "../plugins.hpp"

#include <cydsp/processors/Biquad.h>
#include <cydsp/processors/FilterDesign.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace cy::audio::tools {
namespace {

constexpr double frequency_limit = 0.47; // Fraction of the sample rate.
constexpr std::size_t block_frames = 1024;

class Sections {
public:
    explicit Sections(int rate) : rate_(rate) {}

    void butterworth(cydsp::BiquadType response, double cutoff, unsigned order) {
        std::array<cydsp::BiquadCoefficients, 8> designed{};
        std::size_t count = 0;
        cydsp::IirDesign design;
        design.family = cydsp::IirFamily::butterworth;
        design.response = response;
        design.order = order;
        design.sampleRate = rate_;
        design.cutoff = cutoff;
        check(cydsp::designIir(design, designed, count), "Filter design");
        sections_.insert(sections_.end(), designed.begin(), designed.begin() + static_cast<std::ptrdiff_t>(count));
    }

    // High-pass cutoffs above the limit are clamped to it; 0 disables the filter.
    void high_pass(double cutoff, unsigned order) {
        if (cutoff <= 0) return;
        butterworth(cydsp::BiquadType::highPass, std::min(cutoff, limit()), order);
    }

    // Low-pass cutoffs at or above the limit leave the band untouched.
    void low_pass(double cutoff, unsigned order) {
        if (cutoff <= 0 || cutoff >= limit()) return;
        butterworth(cydsp::BiquadType::lowPass, cutoff, order);
    }

    void bell(double hz, double gain_db, double q) {
        if (gain_db == 0 || hz <= 0 || hz >= limit()) return;
        cydsp::BiquadCoefficients coefficients;
        check(cydsp::designPeakingBiquad(rate_, hz, q, gain_db, coefficients), "Bell design");
        sections_.push_back(coefficients);
    }

    [[nodiscard]] const std::vector<cydsp::BiquadCoefficients>& list() const noexcept { return sections_; }

private:
    [[nodiscard]] double limit() const { return frequency_limit * rate_; }
    int rate_;
    std::vector<cydsp::BiquadCoefficients> sections_;
};

PluginParameter bell_frequency(int index, double default_hz) {
    const auto name = std::to_string(index);
    return number("bell" + name + "_hz", "Bell " + name + " frequency", "Hz", 20, 20000, default_hz,
        "Centre frequency of bell " + name + ".");
}

PluginParameter bell_gain(int index) {
    const auto name = std::to_string(index);
    return number("bell" + name + "_gain_db", "Bell " + name + " gain", "dB", -24, 24, 0,
        "Boost or cut of bell " + name + "; 0 dB bypasses it.");
}

PluginParameter bell_q(int index) {
    const auto name = std::to_string(index);
    return number("bell" + name + "_q", "Bell " + name + " Q", "", 0.1, 20, 1,
        "Width of bell " + name + ": higher values affect a narrower band.");
}

class Equalizer final : public BasicPlugin {
public:
    Equalizer() : BasicPlugin({.id = "cy.equalizer", .version = "1.0.0", .kind = PluginKind::processor,
        .label = "Equalizer", .category = "Filters",
        .summary = "Shapes the spectrum with Butterworth high-pass and low-pass filters, three bells and presets.",
        .scope = PluginScope::selection,
        .parameters = {
            choice("preset", "Preset",
                {{"custom", "Custom"}, {"telephone", "Telephone band (300 to 3400 Hz)"},
                    {"speech", "Speech clarity"}, {"rumble", "Rumble removal"}, {"hiss", "Hiss reduction"}},
                "custom", "Filters added on top of the explicit settings below."),
            number("high_pass_hz", "High-pass", "Hz", 0, 2000, 0,
                "Cutoff of a fourth-order Butterworth high-pass filter; 0 turns it off."),
            number("low_pass_hz", "Low-pass", "Hz", 0, 24000, 0,
                "Cutoff of a fourth-order Butterworth low-pass filter; 0 turns it off."),
            bell_frequency(1, 250), bell_gain(1), bell_q(1),
            bell_frequency(2, 1000), bell_gain(2), bell_q(2),
            bell_frequency(3, 4000), bell_gain(3), bell_q(3),
        }}) {}

    [[nodiscard]] AudioBuffer process(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        auto samples = mono(request.input.audio);
        if (rate < 8000) fail(ErrorCode::invalid_argument, "The equalizer needs a sample rate of at least 8 kHz");
        const auto& parameters = request.parameters;
        Sections sections(rate);
        sections.high_pass(parameters.number("high_pass_hz"), 4);
        sections.low_pass(parameters.number("low_pass_hz"), 4);
        for (int index = 1; index <= 3; ++index) {
            const auto name = "bell" + std::to_string(index);
            sections.bell(parameters.number(name + "_hz"), parameters.number(name + "_gain_db"), parameters.number(name + "_q"));
        }
        const auto& preset = parameters.choice("preset");
        if (preset == "telephone") {
            sections.high_pass(300, 6);
            sections.low_pass(3400, 6);
        } else if (preset == "speech") {
            sections.high_pass(100, 2);
            sections.bell(3000, 6, 1);
        } else if (preset == "rumble") {
            sections.high_pass(120, 4);
        } else if (preset == "hiss") {
            sections.low_pass(5000, 4);
        }

        const auto& list = sections.list();
        for (std::size_t index = 0; index < list.size(); ++index) {
            cydsp::Biquad<float> biquad;
            check(biquad.prepare(spec(rate, 1, block_frames)), "Filter preparation");
            check(biquad.setCoefficients(list[index]), "Filter coefficients");
            for (std::size_t position = 0; position < samples.size(); position += block_frames) {
                if ((position / block_frames) % 256 == 0) {
                    context.check();
                    context.progress((static_cast<double>(index)
                        + static_cast<double>(position) / static_cast<double>(samples.size())) / static_cast<double>(list.size()));
                }
                const auto length = std::min(block_frames, samples.size() - position);
                float* data = samples.data() + position;
                const float* source = data;
                check(biquad.process(cydsp::AudioBlock<const float>(&source, 1, length), cydsp::AudioBlock<float>(&data, 1, length)),
                    "Filtering");
            }
        }
        context.progress(1);
        return mono_buffer(std::move(samples), rate);
    }
};

} // namespace

std::shared_ptr<const Plugin> make_equalizer() {
    return std::make_shared<Equalizer>();
}

} // namespace cy::audio::tools
