#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <limits>
#include <numeric>

namespace cy::audio::tools {
namespace {

constexpr std::size_t max_points = 4000;
constexpr std::size_t max_events = 500;
constexpr double nan = std::numeric_limits<double>::quiet_NaN();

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

struct Segment {
    std::uint64_t begin{}; // Relative to the input.
    std::uint64_t end{};
    double correlation{nan};
    double delay_ms{nan};
    double balance_db{nan};
    bool silent{true};
    bool dual_mono{};
};

PluginDescriptor make_descriptor() {
    PluginDescriptor descriptor{.id = "cy.stereo_field", .version = "1.0.0", .kind = PluginKind::analyzer,
        .label = "Stereo field", .category = "Channels",
        .summary = "Measures inter-channel correlation, delay and balance, and finds dual mono, polarity inversions and stereo changes."};
    descriptor.multichannel = true;
    descriptor.parameters = {
        number("segment_s", "Segment", "s", 0.1, 5, 0.5, "Length of the segments measured one after the other."),
    };
    return descriptor;
}

class StereoField final : public BasicPlugin {
public:
    StereoField() : BasicPlugin(make_descriptor()) {}

    [[nodiscard]] PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        const auto& audio = request.input.audio;
        const auto rate = audio.sample_rate;
        if (audio.channels < 2) fail(ErrorCode::invalid_argument, "Stereo field needs at least two channels");
        if (rate <= 0) fail(ErrorCode::invalid_argument, "Stereo field needs a valid sample rate");
        const auto channels = static_cast<std::size_t>(audio.channels);
        const auto frames = audio.frame_count();
        const auto minimum = static_cast<std::size_t>(frames_for(0.05, rate));
        if (frames < minimum) fail(ErrorCode::invalid_argument, "Stereo field needs at least 50 ms of audio");
        auto segment_frames = static_cast<std::size_t>(frames_for(request.parameters.number("segment_s"), rate));
        segment_frames = std::min(segment_frames, frames);
        const auto max_lag = static_cast<std::size_t>(std::llround(rate * 0.005));

        std::vector<Segment> segments;
        for (std::size_t begin = 0; begin < frames; begin += segment_frames) {
            const auto end = std::min(frames, begin + segment_frames);
            if (end - begin < segment_frames / 4 && !segments.empty()) {
                segments.back().end = end;
                break;
            }
            segments.push_back({begin, end});
        }

        const auto fft_size = next_power_of_two(2 * segment_frames + 2 * max_lag + 2);
        Fft fft(fft_size);
        std::vector<float> left(fft_size);
        std::vector<float> right(fft_size);
        std::vector<std::complex<float>> spectrum_left(fft.bins());
        std::vector<std::complex<float>> spectrum_right(fft.bins());
        std::vector<float> correlation(fft_size);
        double total_left = 0;
        double total_right = 0;

        for (std::size_t index = 0; index < segments.size(); ++index) {
            context.check();
            if (index % 16 == 0) context.progress(static_cast<double>(index) / static_cast<double>(segments.size()));
            auto& segment = segments[index];
            const auto length = static_cast<std::size_t>(segment.end - segment.begin);
            std::fill(left.begin(), left.end(), 0.0F);
            std::fill(right.begin(), right.end(), 0.0F);
            double energy_left = 0;
            double energy_right = 0;
            double cross = 0;
            double difference = 0;
            for (std::size_t i = 0; i < length; ++i) {
                const auto* frame = audio.interleaved.data() + (static_cast<std::size_t>(segment.begin) + i) * channels;
                const auto a = std::isfinite(frame[0]) ? frame[0] : 0.0F;
                const auto b = std::isfinite(frame[1]) ? frame[1] : 0.0F;
                left[i] = a;
                right[i] = b;
                energy_left += static_cast<double>(a) * a;
                energy_right += static_cast<double>(b) * b;
                cross += static_cast<double>(a) * b;
                difference += (static_cast<double>(a) - b) * (static_cast<double>(a) - b);
            }
            total_left += energy_left;
            total_right += energy_right;
            const auto silence_floor = 1e-12 * static_cast<double>(length);
            if (energy_left <= silence_floor || energy_right <= silence_floor) continue;
            segment.silent = false;
            segment.correlation = std::clamp(cross / std::sqrt(energy_left * energy_right), -1.0, 1.0);
            segment.balance_db = 10 * std::log10(energy_right / energy_left);
            segment.dual_mono = difference <= 1e-12 * std::max(energy_left, energy_right)
                || (segment.correlation > 0.9999 && std::abs(segment.balance_db) < 0.05);

            // GCC-PHAT: r[k] = sum L[n] R[n + k] with whitened magnitude.
            fft.forward(left, spectrum_left);
            fft.forward(right, spectrum_right);
            double largest = 0;
            for (std::size_t bin = 0; bin < spectrum_left.size(); ++bin) {
                largest = std::max(largest, static_cast<double>(std::abs(spectrum_left[bin]) * std::abs(spectrum_right[bin])));
            }
            const auto threshold = largest * 1e-7;
            std::size_t used = 0;
            for (std::size_t bin = 0; bin < spectrum_left.size(); ++bin) {
                const auto product = std::conj(spectrum_left[bin]) * spectrum_right[bin];
                const auto magnitude = static_cast<double>(std::abs(product));
                if (magnitude > threshold && magnitude > 0) {
                    spectrum_left[bin] = product / static_cast<float>(magnitude);
                    ++used;
                } else {
                    spectrum_left[bin] = {};
                }
            }
            if (used < 8) continue;
            fft.inverse(spectrum_left, correlation);
            const auto value = [&](std::int64_t lag) {
                const auto position = lag >= 0 ? static_cast<std::size_t>(lag) : fft_size - static_cast<std::size_t>(-lag);
                return static_cast<double>(correlation[position]);
            };
            const auto limit = static_cast<std::int64_t>(max_lag);
            std::int64_t best = 0;
            double best_value = -std::numeric_limits<double>::infinity();
            for (std::int64_t lag = -limit; lag <= limit; ++lag) {
                const auto current = value(lag);
                if (current > best_value) {
                    best_value = current;
                    best = lag;
                }
            }
            // Peak height relative to a fully coherent pair (1 for every used bin).
            const auto coherence = best_value * static_cast<double>(fft_size) / (2.0 * static_cast<double>(used));
            if (coherence < 0.05) continue;
            double offset = 0;
            if (best > -limit && best < limit) {
                const auto before = value(best - 1);
                const auto after = value(best + 1);
                const auto curvature = before - 2 * best_value + after;
                if (curvature < 0) offset = std::clamp(0.5 * (before - after) / curvature, -0.5, 0.5);
            }
            segment.delay_ms = (static_cast<double>(best) + offset) * 1000.0 / rate;
        }

        PluginResult result;
        const auto first = request.input.first_frame;
        const auto start_seconds = seconds(first, rate);
        PluginSeries correlation_series{.id = "correlation", .label = "Correlation", .x_unit = "s", .y_unit = ""};
        PluginSeries delay_series{.id = "delay", .label = "Inter-channel delay", .x_unit = "s", .y_unit = "ms"};
        PluginSeries balance_series{.id = "balance", .label = "Level balance", .x_unit = "s", .y_unit = "dB"};
        std::vector<double> correlations;
        std::vector<double> delays;
        std::size_t active = 0;
        std::size_t dual = 0;
        for (const auto& segment : segments) {
            const auto centre = start_seconds + seconds((segment.begin + segment.end) / 2, rate);
            correlation_series.x.push_back(centre);
            correlation_series.y.push_back(segment.correlation);
            delay_series.x.push_back(centre);
            delay_series.y.push_back(segment.delay_ms);
            balance_series.x.push_back(centre);
            balance_series.y.push_back(segment.balance_db);
            if (segment.silent) continue;
            ++active;
            if (segment.dual_mono) ++dual;
            correlations.push_back(segment.correlation);
            if (std::isfinite(segment.delay_ms)) delays.push_back(segment.delay_ms);
        }

        // Events: stretches of dual mono and of inverted polarity, and abrupt changes.
        bool truncated = false;
        const auto add_event = [&](PluginEvent event) {
            if (result.events.size() >= max_events) {
                truncated = true;
                return;
            }
            result.events.push_back(std::move(event));
        };
        const auto stretches = [&](auto predicate, const std::string& kind, const std::string& label, EventSeverity severity) {
            std::size_t index = 0;
            while (index < segments.size()) {
                if (!predicate(segments[index])) {
                    ++index;
                    continue;
                }
                auto last = index;
                double sum = 0;
                while (last < segments.size() && predicate(segments[last])) sum += segments[last++].correlation;
                const auto count = last - index;
                PluginEvent event;
                event.kind = kind;
                event.label = label;
                event.frames = {first + segments[index].begin, first + segments[last - 1].end};
                event.score = sum / static_cast<double>(count);
                event.severity = severity;
                event.detail = "mean correlation " + format_number(event.score, 5) + " over "
                    + format_number(seconds(segments[last - 1].end - segments[index].begin, rate), 2) + " s";
                add_event(std::move(event));
                index = last;
            }
        };
        stretches([](const Segment& s) { return !s.silent && s.dual_mono; }, "dual_mono",
            "Identical channels (dual mono)", EventSeverity::notice);
        stretches([](const Segment& s) { return !s.silent && s.correlation < -0.9; }, "polarity",
            "Opposite polarity between channels", EventSeverity::warning);
        const Segment* previous = nullptr;
        for (const auto& segment : segments) {
            if (segment.silent) continue;
            if (previous) {
                const auto delay_change = std::isfinite(segment.delay_ms) && std::isfinite(previous->delay_ms)
                    ? std::abs(segment.delay_ms - previous->delay_ms) : 0.0;
                const auto correlation_change = std::abs(segment.correlation - previous->correlation);
                if (delay_change > 0.5 || correlation_change > 0.5) {
                    PluginEvent event;
                    event.kind = "stereo_change";
                    event.label = "Abrupt change of the stereo image";
                    event.frames = {first + segment.begin, first + segment.end};
                    event.related = FrameRange{first + previous->begin, first + previous->end};
                    event.score = std::max(delay_change, correlation_change);
                    event.severity = EventSeverity::notice;
                    event.detail = "delay " + format_number(previous->delay_ms, 3) + " -> " + format_number(segment.delay_ms, 3)
                        + " ms, correlation " + format_number(previous->correlation, 3) + " -> "
                        + format_number(segment.correlation, 3);
                    add_event(std::move(event));
                }
            }
            previous = &segment;
        }
        std::sort(result.events.begin(), result.events.end(), [](const PluginEvent& a, const PluginEvent& b) {
            return a.frames.begin != b.frames.begin ? a.frames.begin < b.frames.begin : a.kind < b.kind;
        });

        if (active == 0) {
            result.notes.push_back("At least one channel is silent in every segment: correlation and delay cannot be measured.");
        } else {
            const auto mean = std::accumulate(correlations.begin(), correlations.end(), 0.0) / static_cast<double>(correlations.size());
            result.metrics.push_back({"mean_correlation", "Mean correlation", "", mean, 1e-4});
            result.metrics.push_back({"dual_mono_ratio", "Dual mono", "%", 100.0 * static_cast<double>(dual) / static_cast<double>(active), 0.01});
        }
        if (!delays.empty()) {
            result.metrics.push_back({"median_delay_ms", "Median inter-channel delay", "ms", median(delays), 1e-3});
        } else if (active > 0) {
            result.notes.push_back("No segment gave a reliable inter-channel delay.");
        }
        if (total_left > 0 && total_right > 0) {
            result.metrics.push_back({"balance_db", "Level balance", "dB", 10 * std::log10(total_right / total_left), 0.01});
        } else {
            result.notes.push_back("One channel is digital silence: the level balance is not defined.");
        }
        if (truncated) result.notes.push_back("Only the first 500 events are listed.");
        if (audio.channels > 2) result.notes.push_back("Only the first two channels are analysed.");
        result.notes.push_back("Delay is positive when the second channel lags the first; balance is positive when the second "
            "channel is louder.");
        result.notes.push_back("Delay is found by GCC-PHAT within +/- 5 ms per segment; tonal or very narrow-band material can "
            "give ambiguous delays.");
        if (dual > 0) {
            result.notes.push_back("Identical channels suggest a mono source duplicated into a stereo file.");
        }
        decimate(correlation_series);
        decimate(delay_series);
        decimate(balance_series);
        result.series.push_back(std::move(correlation_series));
        result.series.push_back(std::move(delay_series));
        result.series.push_back(std::move(balance_series));
        result.event_frame_tolerance = segment_frames;
        result.summary = active == 0 ? "No segment has signal on both channels."
            : "Mean correlation " + format_number(result.metrics.front().value, 3) + ", dual mono in "
                + format_number(100.0 * static_cast<double>(dual) / static_cast<double>(active), 0) + " % of the segments.";
        context.progress(1.0);
        return result;
    }
};

} // namespace

std::shared_ptr<const Plugin> make_stereo_field() {
    return std::make_shared<StereoField>();
}

} // namespace cy::audio::tools
