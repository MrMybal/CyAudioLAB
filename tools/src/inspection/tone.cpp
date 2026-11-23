#include "../common.hpp"
#include "../plugins.hpp"

#include <cydsp/analysis/Diagnostics.h>

#include <algorithm>
#include <limits>
#include <numbers>
#include <numeric>

namespace cy::audio::tools {
namespace {

constexpr std::size_t max_points = 4000;

void decimate(PluginSeries& series) {
    if (series.x.size() <= max_points) return;
    const auto stride = (series.x.size() + max_points - 1) / max_points;
    std::vector<double> x;
    std::vector<double> y;
    for (std::size_t i = 0; i < series.x.size(); i += stride) {
        x.push_back(series.x[i]);
        y.push_back(series.y[i]);
    }
    series.x = std::move(x);
    series.y = std::move(y);
}

std::span<const float> mono_view(const AudioView& audio, std::vector<float>& storage) {
    if (audio.channels == 1) return audio.interleaved;
    storage = mono(audio);
    return storage;
}

std::size_t previous_power_of_two(std::size_t value) {
    std::size_t result = 1;
    while (result * 2 <= value) result *= 2;
    return result;
}

double wrap(double phase) {
    while (phase > std::numbers::pi) phase -= 2 * std::numbers::pi;
    while (phase <= -std::numbers::pi) phase += 2 * std::numbers::pi;
    return phase;
}

PluginDescriptor make_descriptor() {
    PluginDescriptor descriptor{.id = "cy.tone", .version = "1.0.0", .kind = PluginKind::analyzer,
        .label = "Tone and distortion", .category = "Measurement",
        .summary = "Measures the frequency, level, stability and harmonic distortion of the dominant tone."};
    descriptor.uses_band = true;
    descriptor.parameters = {
        integer("harmonics", "Harmonics", "", 2, 20, 10, "Number of harmonics, fundamental included, fitted for THD."),
    };
    return descriptor;
}

class Tone final : public BasicPlugin {
public:
    Tone() : BasicPlugin(make_descriptor()) {}

    [[nodiscard]] PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        if (rate <= 0) fail(ErrorCode::invalid_argument, "Tone measurement needs a valid sample rate");
        std::vector<float> storage;
        const auto samples = mono_view(request.input.audio, storage);
        const auto frames = samples.size();
        if (frames < std::max<std::size_t>(256, static_cast<std::size_t>(frames_for(0.05, rate)))) {
            fail(ErrorCode::invalid_argument, "Tone measurement needs at least 50 ms of audio");
        }
        const auto nyquist = rate / 2.0;
        double low = 20;
        double high = nyquist * 0.98;
        if (request.band) {
            low = std::max(low, request.band->low_hz);
            high = std::min(high, request.band->high_hz);
            if (!(high > low)) fail(ErrorCode::invalid_argument, "The selected band is outside the measurable range");
        }

        // Coarse peak on the averaged power spectrum.
        const auto fft_size = std::clamp(previous_power_of_two(frames), std::size_t{256},
            next_power_of_two(static_cast<std::size_t>(rate) / 4));
        const auto hop = fft_size / 2;
        Fft fft(fft_size);
        const auto window = hann(fft_size, false);
        std::vector<float> frame(fft_size);
        std::vector<std::complex<float>> bins(fft.bins());
        std::vector<double> average(fft.bins(), 0.0);
        std::size_t count = 0;
        for (std::size_t start = 0; start + fft_size <= std::max(frames, fft_size); start += hop) {
            if (count % 64 == 0) {
                context.check();
                context.progress(0.4 * static_cast<double>(start) / static_cast<double>(frames));
            }
            for (std::size_t i = 0; i < fft_size; ++i) {
                const auto value = start + i < frames ? samples[start + i] : 0.0F;
                frame[i] = (std::isfinite(value) ? value : 0.0F) * window[i];
            }
            fft.forward(frame, bins);
            for (std::size_t bin = 0; bin < bins.size(); ++bin) average[bin] += std::norm(bins[bin]);
            ++count;
            if (start + fft_size >= frames) break;
        }
        const auto bin_hz = static_cast<double>(rate) / static_cast<double>(fft_size);
        const auto first_bin = std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(low / bin_hz)));
        const auto last_bin = std::min(bins.size() - 2, static_cast<std::size_t>(std::floor(high / bin_hz)));
        if (last_bin < first_bin) fail(ErrorCode::invalid_argument, "The selected band is narrower than the frequency resolution");
        auto peak = first_bin;
        for (auto bin = first_bin; bin <= last_bin; ++bin) {
            if (average[bin] > average[peak]) peak = bin;
        }
        const auto total = std::accumulate(average.begin() + 1, average.end(), 0.0);
        if (!(average[peak] > 0) || average[peak] < total * 1e-6) {
            fail(ErrorCode::invalid_argument, "No tone was found in the input");
        }
        double coarse = static_cast<double>(peak) * bin_hz;
        {
            const auto a = std::log(std::max(average[peak - 1], 1e-300));
            const auto b = std::log(average[peak]);
            const auto c = std::log(std::max(average[peak + 1], 1e-300));
            const auto curvature = a - 2 * b + c;
            if (curvature < 0) coarse += std::clamp(0.5 * (a - c) / curvature, -0.5, 0.5) * bin_hz;
        }

        // Phase of 100 ms segments demodulated at the coarse frequency: the phase advance gives the frequency offset.
        const auto segment = static_cast<std::size_t>(frames_for(0.1, rate));
        const auto segments = frames / segment;
        const auto segment_window = hann(segment, false);
        std::vector<std::complex<double>> phasors;
        phasors.reserve(segments);
        const auto omega = 2 * std::numbers::pi * coarse / rate;
        for (std::size_t index = 0; index < segments; ++index) {
            if (index % 32 == 0) {
                context.check();
                context.progress(0.4 + 0.4 * static_cast<double>(index) / static_cast<double>(segments));
            }
            const auto start = index * segment;
            const auto start_phase = std::fmod(coarse * static_cast<double>(start) / rate, 1.0) * 2 * std::numbers::pi;
            std::complex<double> rotor = std::polar(1.0, -start_phase);
            const std::complex<double> step = std::polar(1.0, -omega);
            std::complex<double> sum{};
            for (std::size_t i = 0; i < segment; ++i) {
                const auto value = samples[start + i];
                sum += rotor * (static_cast<double>(std::isfinite(value) ? value : 0.0F) * segment_window[i]);
                rotor *= step;
            }
            phasors.push_back(sum);
        }
        const auto period = static_cast<double>(segment) / rate;
        double frequency = coarse;
        PluginSeries series{.id = "frequency", .label = "Tone frequency", .x_unit = "s", .y_unit = "Hz",
            .display = SeriesDisplay::track};
        std::vector<double> local;
        PluginResult result;
        if (segments >= 2) {
            std::vector<double> magnitudes;
            for (const auto& phasor : phasors) magnitudes.push_back(std::abs(phasor));
            const auto reference = median(magnitudes);
            const auto start_seconds = seconds(request.input.first_frame, rate);
            double delta_sum = 0;
            std::size_t delta_count = 0;
            for (std::size_t index = 1; index < segments; ++index) {
                const bool valid = magnitudes[index] > 0.1 * reference && magnitudes[index] > 0;
                const bool previous_valid = magnitudes[index - 1] > 0.1 * reference && magnitudes[index - 1] > 0;
                series.x.push_back(start_seconds + seconds(index * segment, rate));
                if (valid && previous_valid) {
                    const auto delta = wrap(std::arg(phasors[index]) - std::arg(phasors[index - 1]));
                    const auto value = coarse + delta / (2 * std::numbers::pi * period);
                    series.y.push_back(value);
                    local.push_back(value);
                    delta_sum += delta;
                    ++delta_count;
                } else {
                    series.y.push_back(std::numeric_limits<double>::quiet_NaN());
                }
            }
            if (delta_count > 0) {
                frequency = coarse + delta_sum / static_cast<double>(delta_count) / (2 * std::numbers::pi * period);
            }
        }

        result.metrics.push_back({"frequency_hz", "Frequency", "Hz", frequency, 1e-3});

        // Level and distortion on at most one second in the middle of the input.
        const auto fit_length = std::min<std::size_t>({frames, static_cast<std::size_t>(rate), std::size_t{1} << 24});
        const auto fit_start = (frames - fit_length) / 2;
        std::vector<float> fit(samples.begin() + static_cast<std::ptrdiff_t>(fit_start),
            samples.begin() + static_cast<std::ptrdiff_t>(fit_start + fit_length));
        for (auto& value : fit) {
            if (!std::isfinite(value)) value = 0;
        }
        context.check();
        const auto harmonics = static_cast<unsigned>(request.parameters.number("harmonics"));
        cydsp::DistortionReport report;
        const auto status = cydsp::measureDistortion<float>(fit, rate, frequency, report, harmonics);
        if (status == cydsp::Status::ok) {
            result.metrics.push_back({"level_dbfs", "Level", "dBFS", amplitude_db(report.fundamentalRms * std::sqrt(2.0)), 0.01});
            result.metrics.push_back({"thd_percent", "THD", "%", 100 * report.thd, 1e-3});
            result.metrics.push_back({"thd_n_percent", "THD+N", "%", 100 * report.thdPlusNoise, 1e-3});
            if (report.measuredHarmonics < harmonics) {
                result.notes.push_back("Only " + std::to_string(report.measuredHarmonics)
                    + " harmonics are below the Nyquist frequency and were measured.");
            }
        } else {
            result.notes.push_back("The harmonic fit failed: level and distortion are not reported.");
        }
        if (local.size() >= 2) {
            const auto mean = std::accumulate(local.begin(), local.end(), 0.0) / static_cast<double>(local.size());
            double variance = 0;
            for (const auto value : local) variance += (value - mean) * (value - mean);
            result.metrics.push_back({"frequency_stability_hz", "Frequency stability", "Hz",
                std::sqrt(variance / static_cast<double>(local.size())), 1e-3});
            result.metrics.push_back({"drift_hz", "Frequency drift", "Hz", local.back() - local.front(), 1e-3});
        } else {
            result.notes.push_back("The input is too short for 100 ms segments: stability and drift are not reported.");
        }
        decimate(series);
        if (!series.x.empty()) result.series.push_back(std::move(series));
        result.notes.push_back("Level is the peak amplitude of the fitted fundamental (a full-scale sine reads 0 dBFS).");
        result.notes.push_back("THD and THD+N come from a least-squares fit of the fundamental and its harmonics over at "
            "most one second in the middle of the input.");
        result.notes.push_back("Segment frequencies come from the phase advance between 100 ms segments; they are only "
            "meaningful for a steady tone that dominates its band.");
        result.summary = "Tone at " + format_number(frequency, 2) + " Hz"
            + (status == cydsp::Status::ok ? ", THD " + format_number(100 * report.thd, 3) + " %." : ".");
        context.progress(1.0);
        return result;
    }
};

} // namespace

std::shared_ptr<const Plugin> make_tone() {
    return std::make_shared<Tone>();
}

} // namespace cy::audio::tools
