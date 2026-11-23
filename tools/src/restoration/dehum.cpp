#include "../common.hpp"
#include "../plugins.hpp"

#include <cydsp/processors/Restoration.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace cy::audio::tools {
namespace {

constexpr double harmonic_limit = 0.45;   // Fraction of the sample rate.
constexpr int analysis_rate = 2000;       // Hum estimation runs on a resampled copy.
constexpr double estimate_seconds = 30;
constexpr std::size_t estimate_harmonics = 4;
constexpr double search_hz = 0.6;
constexpr double search_step_hz = 0.02;

// Power of one frequency in already windowed samples (Goertzel recursion).
double goertzel(std::span<const float> samples, double rate, double hz) {
    const auto coefficient = 2 * std::cos(2 * std::numbers::pi * hz / rate);
    double s1 = 0;
    double s2 = 0;
    for (const auto sample : samples) {
        const auto s = static_cast<double>(sample) + coefficient * s1 - s2;
        s2 = s1;
        s1 = s;
    }
    return std::max(0.0, s1 * s1 + s2 * s2 - coefficient * s1 * s2);
}

double harmonic_score(std::span<const float> samples, double rate, double fundamental) {
    double score = 0;
    for (std::size_t harmonic = 1; harmonic <= estimate_harmonics; ++harmonic) {
        const auto hz = fundamental * static_cast<double>(harmonic);
        if (hz >= harmonic_limit * rate) break;
        score += goertzel(samples, rate, hz);
    }
    return score;
}

struct Estimate {
    double hz{};
    double score{};
};

// Finest hum frequency within +/- search_hz of a nominal mains frequency.
Estimate refine(std::span<const float> samples, double rate, double nominal, PluginContext& context) {
    const auto steps = static_cast<int>(std::lround(search_hz / search_step_hz));
    std::vector<double> scores;
    scores.reserve(static_cast<std::size_t>(2 * steps + 1));
    for (int step = -steps; step <= steps; ++step) {
        if (step % 16 == 0) context.check();
        scores.push_back(harmonic_score(samples, rate, nominal + step * search_step_hz));
    }
    const auto best = static_cast<std::size_t>(std::max_element(scores.begin(), scores.end()) - scores.begin());
    if (!(scores[best] > 0)) return {nominal, 0};
    double offset = 0;
    if (best > 0 && best + 1 < scores.size()) {
        const auto left = scores[best - 1];
        const auto centre = scores[best];
        const auto right = scores[best + 1];
        const auto curvature = left - 2 * centre + right;
        if (curvature < 0) offset = std::clamp(0.5 * (left - right) / curvature, -0.5, 0.5);
    }
    const auto hz = nominal + (static_cast<double>(best) - steps + offset) * search_step_hz;
    return {hz, scores[best]};
}

// Phase refinement: the phase advance of each harmonic between consecutive half-second segments measures the
// remaining frequency error far more finely than the spectral peak (unambiguous within +/- 1 Hz per harmonic).
double phase_refine(std::span<const float> samples, double rate, double hz, PluginContext& context) {
    const auto segment = static_cast<std::size_t>(0.5 * rate);
    const auto segments = segment ? samples.size() / segment : 0;
    if (segments < 2) return hz;
    const auto window = hann(segment, false);
    double numerator = 0;
    double denominator = 0;
    for (std::size_t harmonic = 1; harmonic <= estimate_harmonics; ++harmonic) {
        const auto frequency = hz * static_cast<double>(harmonic);
        if (frequency >= harmonic_limit * rate) break;
        context.check();
        const auto step = 2 * std::numbers::pi * frequency / rate;
        std::complex<double> previous;
        std::complex<double> sum;
        for (std::size_t k = 0; k < segments; ++k) {
            std::complex<double> value;
            const auto* first = samples.data() + k * segment;
            for (std::size_t i = 0; i < segment; ++i) {
                value += static_cast<double>(first[i]) * window[i] * std::polar(1.0, -step * static_cast<double>(i));
            }
            if (k > 0) sum += value * std::conj(previous);
            previous = value;
        }
        // Expected advance at the trial frequency over one segment, removed before measuring the error.
        sum *= std::polar(1.0, -step * static_cast<double>(segment));
        const auto weight = std::abs(sum) * static_cast<double>(harmonic);
        if (!(weight > 0)) continue;
        const auto error = std::arg(sum) / (2 * std::numbers::pi * static_cast<double>(harmonic) * (static_cast<double>(segment) / rate));
        numerator += weight * error;
        denominator += weight;
    }
    return denominator > 0 ? hz + std::clamp(numerator / denominator, -search_hz, search_hz) : hz;
}

double estimate_fundamental(std::span<const float> samples, int rate, PluginContext& context) {
    const auto count = std::min<std::size_t>(samples.size(), static_cast<std::size_t>(estimate_seconds * rate));
    const auto analysed = resample(AudioView{samples.first(count), rate, 1}, analysis_rate);
    std::vector<float> windowed = analysed.interleaved;
    const auto window = hann(windowed.size(), false);
    for (std::size_t i = 0; i < windowed.size(); ++i) windowed[i] *= window[i];
    context.progress(0.1);
    const auto fifty = refine(windowed, analysed.sample_rate, 50, context);
    const auto sixty = refine(windowed, analysed.sample_rate, 60, context);
    const auto& best = sixty.score > fifty.score ? sixty : fifty;
    if (!(best.score > 0)) return best.hz;
    const auto refined = phase_refine(analysed.interleaved, analysed.sample_rate, best.hz, context);
    context.progress(0.2);
    return refined;
}

class Dehum final : public BasicPlugin {
public:
    Dehum() : BasicPlugin({.id = "cy.dehum", .version = "1.0.0", .kind = PluginKind::processor,
        .label = "Mains hum removal", .category = "Restoration",
        .summary = "Removes mains hum with narrow notches at the fundamental and its harmonics.",
        .scope = PluginScope::selection,
        .parameters = {
            choice("fundamental", "Fundamental", {{"auto", "Automatic"}, {"hz50", "50 Hz"}, {"hz60", "60 Hz"}}, "auto",
                "Mains frequency; automatic measures 50 or 60 Hz and the exact frequency on the first 30 seconds."),
            integer("harmonics", "Harmonics", "", 1, 32, 8,
                "Number of harmonics notched, the fundamental included."),
            number("q", "Notch Q", "", 5, 100, 30, "Sharpness of each notch: higher values remove a narrower band."),
            number("reduction_db", "Reduction", "dB", 6, 80, 60, "Attenuation at the centre of each notch."),
        }}) {}

    [[nodiscard]] AudioBuffer process(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        auto samples = mono(request.input.audio);
        if (rate < 8000) fail(ErrorCode::invalid_argument, "Mains hum removal needs a sample rate of at least 8 kHz");
        if (samples.empty()) return mono_buffer(std::move(samples), rate);
        const auto& parameters = request.parameters;
        const auto& mode = parameters.choice("fundamental");
        const auto fundamental = mode == "hz50" ? 50.0 : mode == "hz60" ? 60.0 : estimate_fundamental(samples, rate, context);
        const auto requested = static_cast<std::size_t>(std::lround(parameters.number("harmonics")));
        const auto possible = static_cast<std::size_t>(std::floor(harmonic_limit * rate / fundamental));
        const auto harmonics = std::clamp<std::size_t>(std::min(requested, possible), 1, 32);

        // Double precision: in single precision the coefficient rounding of a 50 Hz notch at 48 kHz moves its centre by
        // a few hundredths of a hertz, which limits its depth to about 30 dB.
        constexpr std::size_t block = 1024;
        cydsp::Dehum<double> dehum;
        check(dehum.prepare(spec(rate, 1, block), harmonics), "Hum filter preparation");
        check(dehum.setParameters({.fundamentalHz = fundamental, .q = parameters.number("q"),
            .reductionDb = parameters.number("reduction_db"), .harmonics = harmonics}), "Hum filter settings");
        std::vector<double> buffer(block);
        for (std::size_t position = 0; position < samples.size(); position += block) {
            if ((position / block) % 64 == 0) {
                context.check();
                context.progress(0.2 + 0.8 * static_cast<double>(position) / static_cast<double>(samples.size()));
            }
            const auto length = std::min(block, samples.size() - position);
            std::copy_n(samples.begin() + static_cast<std::ptrdiff_t>(position), length, buffer.begin());
            double* data = buffer.data();
            const double* source = data;
            check(dehum.process(cydsp::AudioBlock<const double>(&source, 1, length), cydsp::AudioBlock<double>(&data, 1, length)),
                "Hum filtering");
            for (std::size_t i = 0; i < length; ++i) samples[position + i] = static_cast<float>(buffer[i]);
        }
        context.progress(1);
        return mono_buffer(std::move(samples), rate);
    }
};

} // namespace

std::shared_ptr<const Plugin> make_dehum() {
    return std::make_shared<Dehum>();
}

} // namespace cy::audio::tools
