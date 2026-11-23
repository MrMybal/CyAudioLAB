#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <numbers>

namespace cy::audio::tools {
namespace {

constexpr std::size_t max_points = 4000;
constexpr double nan = std::numeric_limits<double>::quiet_NaN();
constexpr double yin_threshold = 0.2;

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

// YIN on a fixed integration window, with the lag correlation computed by FFT.
class Yin {
public:
    Yin(int rate, double min_hz, double max_hz)
        : window_(static_cast<std::size_t>(std::ceil(rate / min_hz))),
          max_lag_(window_ + 1),
          min_lag_(std::max<std::size_t>(2, static_cast<std::size_t>(std::floor(rate / max_hz)))),
          fft_(next_power_of_two(window_ + max_lag_ + 2)),
          first_(fft_.size()), whole_(fft_.size()), correlation_(fft_.size()),
          spectrum_first_(fft_.bins()), spectrum_whole_(fft_.bins()),
          squares_(window_ + max_lag_ + 2), difference_(max_lag_ + 2), normalised_(max_lag_ + 2) {}

    [[nodiscard]] std::size_t length() const { return window_ + max_lag_ + 1; }

    // segment holds length() samples. Returns the period in samples, or NaN when unvoiced.
    double period(std::span<const float> segment) {
        std::fill(first_.begin(), first_.end(), 0.0F);
        std::fill(whole_.begin(), whole_.end(), 0.0F);
        std::copy_n(segment.begin(), window_, first_.begin());
        std::copy_n(segment.begin(), length(), whole_.begin());
        squares_[0] = 0;
        for (std::size_t i = 0; i < length(); ++i) {
            squares_[i + 1] = squares_[i] + static_cast<double>(segment[i]) * segment[i];
        }
        const auto energy = squares_[window_];
        if (energy / static_cast<double>(window_) < 1e-6) return nan; // Below -60 dBFS RMS.
        fft_.forward(first_, spectrum_first_);
        fft_.forward(whole_, spectrum_whole_);
        for (std::size_t bin = 0; bin < spectrum_first_.size(); ++bin) {
            spectrum_first_[bin] = std::conj(spectrum_first_[bin]) * spectrum_whole_[bin];
        }
        fft_.inverse(spectrum_first_, correlation_);
        double cumulative = 0;
        normalised_[0] = 1;
        for (std::size_t lag = 1; lag <= max_lag_; ++lag) {
            const auto shifted = squares_[lag + window_] - squares_[lag];
            difference_[lag] = std::max(0.0, energy + shifted - 2 * static_cast<double>(correlation_[lag]));
            cumulative += difference_[lag];
            normalised_[lag] = cumulative > 0 ? difference_[lag] * static_cast<double>(lag) / cumulative : 1;
        }
        std::size_t lag = min_lag_;
        while (lag < max_lag_ && normalised_[lag] >= yin_threshold) ++lag;
        if (lag >= max_lag_) return nan;
        while (lag + 1 < max_lag_ && normalised_[lag + 1] < normalised_[lag]) ++lag;
        double offset = 0;
        if (lag > 1) {
            const auto a = normalised_[lag - 1];
            const auto b = normalised_[lag];
            const auto c = normalised_[lag + 1];
            const auto curvature = a - 2 * b + c;
            if (curvature > 0) offset = std::clamp(0.5 * (a - c) / curvature, -0.5, 0.5);
        }
        return static_cast<double>(lag) + offset;
    }

private:
    std::size_t window_{};
    std::size_t max_lag_{};
    std::size_t min_lag_{};
    Fft fft_;
    std::vector<float> first_;
    std::vector<float> whole_;
    std::vector<float> correlation_;
    std::vector<std::complex<float>> spectrum_first_;
    std::vector<std::complex<float>> spectrum_whole_;
    std::vector<double> squares_;
    std::vector<double> difference_;
    std::vector<double> normalised_;
};

// Roots of a monic polynomial z^n + c[1] z^(n-1) + ... + c[n] by the Aberth-Ehrlich iteration.
std::vector<std::complex<double>> roots(const std::vector<double>& coefficients) {
    const auto degree = coefficients.size() - 1;
    std::vector<std::complex<double>> z(degree);
    for (std::size_t k = 0; k < degree; ++k) {
        z[k] = std::polar(0.9, 2 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(degree) + 0.4);
    }
    const auto evaluate = [&](std::complex<double> x, std::complex<double>& derivative) {
        std::complex<double> value = coefficients[0];
        derivative = 0;
        for (std::size_t i = 1; i <= degree; ++i) {
            derivative = derivative * x + value;
            value = value * x + coefficients[i];
        }
        return value;
    };
    for (int iteration = 0; iteration < 300; ++iteration) {
        double largest = 0;
        for (std::size_t k = 0; k < degree; ++k) {
            std::complex<double> derivative;
            const auto value = evaluate(z[k], derivative);
            if (std::abs(value) == 0) continue;
            if (std::abs(derivative) == 0) {
                z[k] += std::complex<double>(1e-6, 1e-6);
                largest = 1;
                continue;
            }
            const auto ratio = value / derivative;
            std::complex<double> sum = 0;
            for (std::size_t j = 0; j < degree; ++j) {
                if (j != k) {
                    const auto gap = z[k] - z[j];
                    if (std::abs(gap) > 0) sum += 1.0 / gap;
                }
            }
            const auto step = ratio / (1.0 - ratio * sum);
            z[k] -= step;
            largest = std::max(largest, std::abs(step));
        }
        if (largest < 1e-12) break;
    }
    return z;
}

struct Formants {
    std::array<double, 3> hz{nan, nan, nan};
};

// LPC formants of a frame: pre-emphasis, Hamming window, autocorrelation, Levinson-Durbin and polynomial roots.
Formants formants(std::span<const float> frame, float previous, int rate, std::size_t order) {
    Formants result;
    const auto size = frame.size();
    std::vector<double> x(size);
    for (std::size_t i = 0; i < size; ++i) {
        const auto before = i > 0 ? frame[i - 1] : previous;
        const auto window = 0.54 - 0.46 * std::cos(2 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(size - 1));
        x[i] = (static_cast<double>(frame[i]) - 0.97 * before) * window;
    }
    std::vector<double> r(order + 1, 0.0);
    for (std::size_t lag = 0; lag <= order; ++lag) {
        for (std::size_t i = lag; i < size; ++i) r[lag] += x[i] * x[i - lag];
    }
    if (!(r[0] > 1e-12)) return result;
    r[0] *= 1 + 1e-9;
    std::vector<double> a(order + 1, 0.0);
    std::vector<double> previous_a(order + 1, 0.0);
    a[0] = 1;
    double error = r[0];
    for (std::size_t i = 1; i <= order; ++i) {
        double sum = r[i];
        for (std::size_t j = 1; j < i; ++j) sum += a[j] * r[i - j];
        const auto reflection = -sum / error;
        previous_a = a;
        for (std::size_t j = 1; j < i; ++j) a[j] = previous_a[j] + reflection * previous_a[i - j];
        a[i] = reflection;
        error *= 1 - reflection * reflection;
        if (!(error > 0)) return result;
    }
    std::vector<double> candidates;
    for (const auto& root : roots(a)) {
        if (root.imag() <= 0) continue;
        const auto magnitude = std::abs(root);
        if (magnitude >= 1 || magnitude <= 0) continue;
        const auto hz = std::arg(root) * rate / (2 * std::numbers::pi);
        const auto bandwidth = -std::log(magnitude) * rate / std::numbers::pi;
        if (hz > 200 && hz < rate / 2.0 - 100 && bandwidth < 500) candidates.push_back(hz);
    }
    std::sort(candidates.begin(), candidates.end());
    for (std::size_t i = 0; i < 3 && i < candidates.size(); ++i) result.hz[i] = candidates[i];
    return result;
}

PluginDescriptor make_descriptor() {
    PluginDescriptor descriptor{.id = "cy.voice", .version = "1.0.0", .kind = PluginKind::analyzer,
        .label = "Pitch and formants", .category = "Speech",
        .summary = "Tracks the fundamental frequency of the voice and its first three formants."};
    descriptor.parameters = {
        number("min_pitch_hz", "Lowest pitch", "Hz", 40, 400, 60, "Lowest fundamental frequency searched."),
        number("max_pitch_hz", "Highest pitch", "Hz", 100, 1000, 500, "Highest fundamental frequency searched."),
        boolean("formants", "Formants", true, "Estimate F1, F2 and F3 on voiced frames."),
        integer("lpc_order", "LPC order", "", 8, 24, 12, "Order of the linear prediction used for the formants."),
    };
    return descriptor;
}

class Voice final : public BasicPlugin {
public:
    Voice() : BasicPlugin(make_descriptor()) {}

    [[nodiscard]] PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        if (rate < 4000) fail(ErrorCode::invalid_argument, "Pitch analysis needs a sample rate of at least 4 kHz");
        std::vector<float> storage;
        std::span<const float> samples = request.input.audio.interleaved;
        if (request.input.audio.channels != 1) {
            storage = mono(request.input.audio);
            samples = storage;
        }
        const auto min_hz = request.parameters.number("min_pitch_hz");
        const auto max_hz = request.parameters.number("max_pitch_hz");
        if (max_hz <= min_hz) fail(ErrorCode::invalid_argument, "The highest pitch must be above the lowest pitch");
        const auto with_formants = request.parameters.flag("formants");
        const auto order = static_cast<std::size_t>(request.parameters.number("lpc_order"));
        const int analysis_rate = rate <= 12000 ? rate : 11025;
        if (max_hz > analysis_rate * 0.4) fail(ErrorCode::invalid_argument, "The highest pitch is too high for the sample rate");

        const auto hop = static_cast<std::size_t>(frames_for(0.01, rate));
        const auto frame_count = samples.size() / hop;
        if (frame_count < 3) fail(ErrorCode::invalid_argument, "Pitch analysis needs at least 30 ms of audio");
        Yin yin(analysis_rate, min_hz, max_hz);
        const auto yin_length = yin.length();
        const auto lpc_length = static_cast<std::size_t>(std::llround(0.025 * analysis_rate));

        std::vector<double> f0(frame_count, nan);
        std::array<std::vector<double>, 3> formant_tracks{std::vector<double>(frame_count, nan),
            std::vector<double>(frame_count, nan), std::vector<double>(frame_count, nan)};

        // Chunks of 20 s with 0.25 s margins are resampled to the analysis rate one after the other.
        const auto chunk = static_cast<std::size_t>(rate) * 20;
        const auto margin = static_cast<std::size_t>(rate) / 4;
        const auto ratio = static_cast<double>(analysis_rate) / rate;
        std::vector<float> segment(yin_length);
        std::vector<float> lpc_frame(lpc_length);
        std::size_t frame = 0;
        for (std::size_t core = 0; core < samples.size() && frame < frame_count; core += chunk) {
            context.check();
            context.progress(static_cast<double>(core) / static_cast<double>(samples.size()));
            const auto core_end = std::min(samples.size(), core + chunk);
            const auto begin = core > margin ? core - margin : 0;
            const auto end = std::min(samples.size(), core_end + margin);
            std::vector<float> resampled;
            if (analysis_rate == rate) {
                resampled.assign(samples.begin() + static_cast<std::ptrdiff_t>(begin), samples.begin() + static_cast<std::ptrdiff_t>(end));
            } else {
                resampled = resample(AudioView{samples.subspan(begin, end - begin), rate, 1}, analysis_rate).interleaved;
            }
            for (auto& value : resampled) {
                if (!std::isfinite(value)) value = 0;
            }
            const auto at = [&](std::int64_t index) {
                return index >= 0 && index < static_cast<std::int64_t>(resampled.size()) ? resampled[static_cast<std::size_t>(index)] : 0.0F;
            };
            for (; frame < frame_count; ++frame) {
                const auto centre = frame * hop + hop / 2;
                if (centre >= core_end) break;
                if (frame % 256 == 0) context.check();
                const auto position = static_cast<std::int64_t>(std::llround(static_cast<double>(centre - begin) * ratio));
                const auto yin_start = position - static_cast<std::int64_t>(yin_length / 2);
                for (std::size_t i = 0; i < yin_length; ++i) segment[i] = at(yin_start + static_cast<std::int64_t>(i));
                const auto period = yin.period(segment);
                if (!std::isfinite(period)) continue;
                const auto hz = analysis_rate / period;
                if (hz < min_hz * 0.97 || hz > max_hz * 1.03) continue;
                f0[frame] = hz;
                if (!with_formants) continue;
                const auto lpc_start = position - static_cast<std::int64_t>(lpc_length / 2);
                for (std::size_t i = 0; i < lpc_length; ++i) lpc_frame[i] = at(lpc_start + static_cast<std::int64_t>(i));
                const auto estimate = formants(lpc_frame, at(lpc_start - 1), analysis_rate, order);
                for (std::size_t k = 0; k < 3; ++k) formant_tracks[k][frame] = estimate.hz[k];
            }
        }

        PluginResult result;
        const auto first = request.input.first_frame;
        std::vector<double> voiced;
        for (const auto value : f0) {
            if (std::isfinite(value)) voiced.push_back(value);
        }
        const auto voiced_ratio = 100.0 * static_cast<double>(voiced.size()) / static_cast<double>(frame_count);
        if (!voiced.empty()) {
            result.metrics.push_back({"f0_median_hz", "Median pitch", "Hz", median(voiced), 0.01});
            result.metrics.push_back({"f0_p5_hz", "Pitch, 5th percentile", "Hz", percentile(voiced, 0.05), 0.01});
            result.metrics.push_back({"f0_p95_hz", "Pitch, 95th percentile", "Hz", percentile(voiced, 0.95), 0.01});
        } else {
            result.notes.push_back("No voiced frame was found: pitch and formants are not reported.");
        }
        result.metrics.push_back({"voiced_ratio", "Voiced frames", "%", voiced_ratio, 0.01});
        const std::array<const char*, 3> formant_ids{"f1_median_hz", "f2_median_hz", "f3_median_hz"};
        const std::array<const char*, 3> formant_labels{"Median F1", "Median F2", "Median F3"};
        std::array<double, 3> formant_medians{nan, nan, nan};
        if (with_formants && !voiced.empty()) {
            for (std::size_t k = 0; k < 3; ++k) {
                formant_medians[k] = median(formant_tracks[k]);
                if (std::isfinite(formant_medians[k])) {
                    result.metrics.push_back({formant_ids[k], formant_labels[k], "Hz", formant_medians[k], 0.01});
                } else {
                    result.notes.push_back(std::string("No reliable estimate for ") + (k == 0 ? "F1" : k == 1 ? "F2" : "F3") + ".");
                }
            }
        }

        const auto add_series = [&](const char* id, const char* label, const std::vector<double>& values) {
            PluginSeries series{.id = id, .label = label, .x_unit = "s", .y_unit = "Hz", .display = SeriesDisplay::track};
            series.x.reserve(frame_count);
            for (std::size_t index = 0; index < frame_count; ++index) {
                series.x.push_back(seconds(first + index * hop + hop / 2, rate));
            }
            series.y = values;
            decimate(series);
            result.series.push_back(std::move(series));
        };
        add_series("f0", "Fundamental frequency", f0);
        if (with_formants) {
            add_series("f1", "Formant F1", formant_tracks[0]);
            add_series("f2", "Formant F2", formant_tracks[1]);
            add_series("f3", "Formant F3", formant_tracks[2]);
        }
        if (frame_count > max_points) {
            result.notes.push_back("The tracks are decimated for display; the statistics use every 10 ms frame.");
        }
        result.notes.push_back("Pitch is estimated with YIN every 10 ms; frames below -60 dBFS or without a clear period are "
            "treated as unvoiced.");
        if (with_formants) {
            result.notes.push_back("Formants come from LPC of order " + std::to_string(order) + " at "
                + std::to_string(analysis_rate) + " Hz on voiced frames; they are indicative and are not a speaker "
                "identification.");
        }
        result.summary = voiced.empty() ? "No voiced speech found."
            : "Median pitch " + format_number(median(voiced), 1) + " Hz over " + format_number(voiced_ratio, 0)
                + " % voiced frames.";
        context.progress(1.0);
        return result;
    }
};

} // namespace

std::shared_ptr<const Plugin> make_voice() {
    return std::make_shared<Voice>();
}

} // namespace cy::audio::tools
