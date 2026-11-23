#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace cy::audio::tools {
namespace {

constexpr double detection_prominence = 8.0;
constexpr double absent_prominence = 3.0;
constexpr std::size_t max_points = 4000;
constexpr std::size_t pooled_bins = 1000;
constexpr std::size_t max_events = 500;

std::span<const float> mono_samples(const AudioView& audio, std::vector<float>& storage) {
    if (audio.channels <= 1) return audio.interleaved;
    storage = mono(audio);
    return storage;
}

struct CepstralPeak {
    double delay{};      // Samples, refined.
    double value{};      // Cepstrum at the peak.
    double prominence{}; // Robust z-score against the delay range.
    double centre{};     // Median of the range.
    double sigma{};      // Robust deviation of the range.
};

CepstralPeak strongest(const std::vector<double>& c, std::size_t first, std::size_t last) {
    std::vector<double> values(c.begin() + static_cast<std::ptrdiff_t>(first), c.begin() + static_cast<std::ptrdiff_t>(last) + 1);
    CepstralPeak peak;
    peak.centre = median(values);
    for (auto& value : values) value = std::abs(value - peak.centre);
    peak.sigma = std::max(1.4826 * median(values), 1e-12);
    auto best = first;
    for (auto n = first; n <= last; ++n) {
        if (std::abs(c[n] - peak.centre) > std::abs(c[best] - peak.centre)) best = n;
    }
    peak.value = c[best];
    peak.prominence = std::abs(c[best] - peak.centre) / peak.sigma;
    peak.delay = static_cast<double>(best);
    if (best > 0 && best + 1 < c.size()) {
        const auto sign = c[best] >= peak.centre ? 1.0 : -1.0;
        const auto left = sign * c[best - 1];
        const auto middle = sign * c[best];
        const auto right = sign * c[best + 1];
        const auto curvature = left - 2 * middle + right;
        if (curvature < 0) peak.delay += std::clamp(0.5 * (left - right) / curvature, -0.5, 0.5);
    }
    return peak;
}

struct Segment {
    std::uint64_t begin{};
    std::uint64_t end{};
    std::size_t frames{};
    CepstralPeak peak;
    std::vector<float> pooled; // max |c - median| over pooled delay bins.
};

class Echo final : public BasicPlugin {
public:
    Echo() : BasicPlugin(make_descriptor()) {}

    [[nodiscard]] PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        if (rate <= 0) fail(ErrorCode::invalid_argument, "The input has no sample rate");
        std::vector<float> storage;
        const auto x = mono_samples(request.input.audio, storage);
        const auto& parameters = request.parameters;
        const auto min_ms = parameters.number("min_delay_ms");
        const auto max_ms = parameters.number("max_delay_ms");
        if (min_ms >= max_ms) fail(ErrorCode::invalid_argument, "The minimum delay must be below the maximum delay");
        const auto first = static_cast<std::size_t>(std::max<long long>(1, std::llround(min_ms * rate / 1000)));
        const auto last = static_cast<std::size_t>(std::max<long long>(static_cast<long long>(first) + 2, std::llround(max_ms * rate / 1000)));

        // Frames three times longer than the largest delay, shortened for short inputs (at least twice the delay).
        auto size = std::max<std::size_t>(1024, next_power_of_two(3 * last));
        while (size > x.size() && size / 2 >= 2 * last + 2) size /= 2;
        if (size > x.size()) {
            fail(ErrorCode::invalid_argument, "The selection is too short for the maximum delay: at least "
                + format_number(static_cast<double>(size) / rate, 2) + " s are needed");
        }
        const auto hop = size / 2;
        const auto frames = 1 + (x.size() - size) / hop;
        const auto window = hann(size, false);

        // Frames with energy: within 30 dB of the loud frames and above -70 dBFS.
        std::vector<double> levels(frames);
        for (std::size_t f = 0; f < frames; ++f) {
            if (f % 64 == 0) context.check();
            const auto* samples = x.data() + f * hop;
            double sum = 0;
            for (std::size_t i = 0; i < size; ++i) sum += static_cast<double>(samples[i]) * samples[i];
            levels[f] = amplitude_db(std::sqrt(sum / static_cast<double>(size)), -200);
        }
        const auto threshold = std::max(-70.0, percentile(levels, 0.9) - 30);

        PluginResult result;
        const auto segment_length = frames_for(parameters.number("segment_s"), rate);
        const auto keep = last + 2;
        const auto pool = std::max<std::size_t>(1, (last - first + pooled_bins) / pooled_bins);
        std::vector<double> total(keep, 0.0);
        std::size_t used = 0;
        std::vector<double> segment_sum(keep, 0.0);
        std::vector<Segment> segments;
        std::uint64_t current = std::numeric_limits<std::uint64_t>::max();
        std::size_t current_frames = 0;
        const auto finish_segment = [&] {
            if (current == std::numeric_limits<std::uint64_t>::max()) return;
            Segment segment;
            segment.begin = current * segment_length;
            segment.end = std::min<std::uint64_t>(x.size(), (current + 1) * segment_length);
            segment.frames = current_frames;
            if (current_frames > 0) {
                for (auto& value : segment_sum) value /= static_cast<double>(current_frames);
                segment.peak = strongest(segment_sum, first, last);
                for (auto n = first; n <= last; n += pool) {
                    double maximum = 0;
                    for (auto k = n; k < std::min(last + 1, n + pool); ++k) maximum = std::max(maximum, std::abs(segment_sum[k] - segment.peak.centre));
                    segment.pooled.push_back(static_cast<float>(maximum));
                }
            }
            segments.push_back(std::move(segment));
            std::fill(segment_sum.begin(), segment_sum.end(), 0.0);
            current_frames = 0;
        };

        Fft fft(size);
        std::vector<float> frame(size);
        std::vector<std::complex<float>> spectrum(fft.bins());
        std::vector<float> cepstrum(size);
        for (std::size_t f = 0; f < frames; ++f) {
            if (f % 8 == 0) {
                context.check();
                context.progress(static_cast<double>(f) / static_cast<double>(frames));
            }
            const auto segment = (f * hop + size / 2) / segment_length;
            if (segment != current) {
                finish_segment();
                current = segment;
            }
            if (levels[f] < threshold) continue;
            const auto* samples = x.data() + f * hop;
            for (std::size_t i = 0; i < size; ++i) frame[i] = samples[i] * window[i];
            fft.forward(frame, spectrum);
            double mean = 0;
            for (const auto& bin : spectrum) mean += std::norm(bin);
            mean /= static_cast<double>(spectrum.size());
            const auto floor = 1e-10 * mean + 1e-30;
            for (auto& bin : spectrum) bin = {static_cast<float>(0.5 * std::log(static_cast<double>(std::norm(bin)) + floor)), 0.0F};
            fft.inverse(spectrum, cepstrum);
            for (std::size_t n = 0; n < keep; ++n) {
                total[n] += cepstrum[n];
                segment_sum[n] += cepstrum[n];
            }
            ++used;
            ++current_frames;
        }
        finish_segment();
        context.progress(0.95);

        if (used == 0) {
            result.summary = "No frame holds enough signal to measure an echo.";
            result.metrics.push_back({"echo_detected", "Echo detected", "", 0});
            result.notes.push_back("Every frame is below -70 dBFS or 30 dB below the loudest frames.");
            return result;
        }
        for (auto& value : total) value /= static_cast<double>(used);
        const auto overall = strongest(total, first, last);
        const bool found = overall.prominence >= detection_prominence;
        const auto to_ms = [&](double samples) { return 1000.0 * samples / rate; };
        const auto delay_ms = to_ms(overall.delay);
        const auto strength = 2 * (overall.value - overall.centre);

        // Segments whose dominant echo differs from the overall one, or lack it.
        enum class Kind { none, different, absent };
        struct Flag {
            Kind kind{Kind::none};
            double score{};
        };
        std::vector<Flag> flags(segments.size());
        const auto tolerance = std::max(0.001 * rate, 0.05 * overall.delay);
        for (std::size_t s = 0; s < segments.size(); ++s) {
            const auto& segment = segments[s];
            if (segment.frames == 0) continue;
            double at_overall = 0;
            const auto bin = static_cast<std::size_t>((std::llround(overall.delay) - static_cast<long long>(first)) / static_cast<long long>(pool));
            for (auto k = bin > 0 ? bin - 1 : 0; k <= bin + 1 && k < segment.pooled.size(); ++k) {
                at_overall = std::max(at_overall, static_cast<double>(segment.pooled[k]));
            }
            const auto z_overall = at_overall / segment.peak.sigma;
            const bool strong = segment.peak.prominence >= detection_prominence;
            const auto own = std::abs(segment.peak.value - segment.peak.centre);
            if (strong && (!found || (std::abs(segment.peak.delay - overall.delay) > tolerance && at_overall < 0.5 * own))) {
                flags[s] = {Kind::different, segment.peak.prominence};
            } else if (found && z_overall < absent_prominence) {
                flags[s] = {Kind::absent, overall.prominence - z_overall};
            }
        }
        std::size_t changes = 0;
        for (std::size_t s = 0; s < segments.size();) {
            if (flags[s].kind == Kind::none) {
                ++s;
                continue;
            }
            auto end = s + 1;
            double score = flags[s].score;
            while (end < segments.size() && flags[end].kind == flags[s].kind
                && (flags[s].kind == Kind::absent || std::abs(segments[end].peak.delay - segments[s].peak.delay) <= tolerance)) {
                score = std::max(score, flags[end].score);
                ++end;
            }
            ++changes;
            if (result.events.size() < max_events) {
                PluginEvent event;
                event.kind = "echo_change";
                event.frames = {request.input.first_frame + segments[s].begin, request.input.first_frame + segments[end - 1].end};
                event.score = score;
                event.severity = EventSeverity::notice;
                if (flags[s].kind == Kind::different) {
                    const auto local = to_ms(segments[s].peak.delay);
                    event.label = found ? "Echo at " + format_number(local, 1) + " ms instead of " + format_number(delay_ms, 1) + " ms"
                                        : "Local echo at " + format_number(local, 1) + " ms";
                    event.detail = "The dominant cepstral peak of this stretch is at " + format_number(local, 1) + " ms (prominence "
                        + format_number(segments[s].peak.prominence, 1) + "), " + (found ? "unlike the overall echo." : "while the whole selection shows no distinct echo.");
                } else {
                    event.label = "Echo at " + format_number(delay_ms, 1) + " ms absent";
                    event.detail = "The overall echo at " + format_number(delay_ms, 1) + " ms is not visible in this stretch.";
                }
                result.events.push_back(std::move(event));
            }
            s = end;
        }

        result.metrics.push_back({"echo_delay_ms", found ? "Echo delay" : "Strongest cepstral peak", "ms", delay_ms});
        result.metrics.push_back({"echo_strength", "Echo strength", "", strength});
        result.metrics.push_back({"echo_prominence", "Echo prominence", "", overall.prominence});
        result.metrics.push_back({"echo_detected", "Echo detected", "", found ? 1.0 : 0.0});
        result.metrics.push_back({"change_count", "Echo changes", "", static_cast<double>(changes)});

        PluginSeries cepstrum_series;
        cepstrum_series.id = "cepstrum";
        cepstrum_series.label = "Average cepstrum";
        cepstrum_series.x_unit = "ms";
        cepstrum_series.y_unit = "";
        const auto count = last + 1;
        const auto step = (count + max_points - 1) / max_points;
        for (std::size_t n = 0; n < count; n += step) {
            auto chosen = n;
            for (auto k = n; k < std::min(count, n + step); ++k) {
                if (std::abs(total[k]) > std::abs(total[chosen])) chosen = k;
            }
            cepstrum_series.x.push_back(to_ms(static_cast<double>(chosen)));
            cepstrum_series.y.push_back(total[chosen]);
        }
        result.series.push_back(std::move(cepstrum_series));

        PluginSeries delay_series;
        delay_series.id = "segment_delay";
        delay_series.label = "Echo delay by segment";
        delay_series.x_unit = "s";
        delay_series.y_unit = "ms";
        const auto group = (segments.size() + max_points - 1) / std::max<std::size_t>(max_points, 1);
        for (std::size_t s = 0; s < segments.size(); s += std::max<std::size_t>(group, 1)) {
            const auto& segment = segments[s];
            delay_series.x.push_back(seconds(request.input.first_frame + (segment.begin + segment.end) / 2, rate));
            delay_series.y.push_back(segment.frames > 0 && segment.peak.prominence >= detection_prominence
                ? to_ms(segment.peak.delay) : std::numeric_limits<double>::quiet_NaN());
        }
        result.series.push_back(std::move(delay_series));

        if (found) {
            result.summary = "A distinct echo at " + format_number(delay_ms, 1) + " ms (relative level "
                + format_number(amplitude_db(strength, -120), 1) + " dB) is present"
                + (changes ? ", with " + std::to_string(changes) + (changes == 1 ? " stretch" : " stretches") + " of different acoustics." : ".");
        } else {
            result.summary = "No distinct echo between " + format_number(min_ms, 0) + " and " + format_number(max_ms, 0) + " ms was found"
                + (changes ? ", but " + std::to_string(changes) + (changes == 1 ? " stretch shows" : " stretches show") + " a local echo." : ".");
        }
        if (changes > result.events.size()) result.notes.push_back("Only the first " + std::to_string(max_events) + " changes are listed.");
        result.notes.push_back("The cepstrum reveals a discrete reflection or a delayed copy; diffuse reverberation spreads over many delays "
            "and gives no distinct peak.");
        result.notes.push_back("Voice pitch (below about 20 ms), mains hum (20 ms at 50 Hz, 16.7 ms at 60 Hz) and other periodic sounds also "
            "produce cepstral peaks at their period.");
        result.notes.push_back("Strength estimates the relative amplitude of a single delayed copy; frames of "
            + format_number(1000.0 * static_cast<double>(size) / rate, 0) + " ms limit the time resolution of the segment track.");
        context.progress(1.0);
        return result;
    }

private:
    static PluginDescriptor make_descriptor() {
        PluginDescriptor descriptor;
        descriptor.id = "cy.echo";
        descriptor.version = "1.0.0";
        descriptor.kind = PluginKind::analyzer;
        descriptor.label = "Echo and reverberation";
        descriptor.category = "Acoustics";
        descriptor.summary = "Measures discrete echoes with the cepstrum and flags stretches whose acoustics differ.";
        descriptor.scope = PluginScope::selection;
        descriptor.parameters = {
            number("min_delay_ms", "Minimum delay", "ms", 1, 100, 20, "Shortest echo delay searched."),
            number("max_delay_ms", "Maximum delay", "ms", 20, 1000, 300, "Longest echo delay searched."),
            number("segment_s", "Segment", "s", 1, 30, 4, "Duration of the stretches compared with the whole selection."),
        };
        return descriptor;
    }
};

} // namespace

std::shared_ptr<const Plugin> make_echo() {
    return std::make_shared<Echo>();
}

} // namespace cy::audio::tools
