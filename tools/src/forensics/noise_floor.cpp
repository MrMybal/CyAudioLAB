#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <string>
#include <vector>

namespace cy::audio::tools {
namespace {

constexpr double sub_frame_seconds = 0.02;
constexpr std::size_t band_count = 8;
constexpr std::size_t context_segments = 3;
constexpr double silence_dbfs = -140;
constexpr std::size_t max_points = 4000;
constexpr std::size_t max_events = 500;

std::span<const float> mono_samples(const AudioView& audio, std::vector<float>& storage) {
    if (audio.channels <= 1) return audio.interleaved;
    storage = mono(audio);
    return storage;
}

struct Segment {
    std::uint64_t begin{}; // Relative to the analysed samples.
    std::uint64_t end{};
    double floor_db{};
    bool has_shape{};
    std::vector<double> shape; // Band level minus the mean band level, dB.
};

struct Comparison {
    double floor_before{};
    double floor_after{};
    double floor_change{};
    double mean_floor_change{};
    double shape_distance{std::numeric_limits<double>::quiet_NaN()};
    double mean_shape_distance{std::numeric_limits<double>::quiet_NaN()};
};

double shape_distance(const std::vector<double>& a, const std::vector<double>& b) {
    double sum = 0;
    for (std::size_t i = 0; i < a.size(); ++i) sum += (a[i] - b[i]) * (a[i] - b[i]);
    return std::sqrt(sum / static_cast<double>(a.size()));
}

// Medians (and means, for locating the step) of the segments on each side of a boundary.
Comparison compare(const std::vector<Segment>& segments, std::size_t boundary) {
    const auto first = boundary >= context_segments ? boundary - context_segments : 0;
    const auto last = std::min(segments.size(), boundary + context_segments);
    Comparison result;
    const auto side = [&](std::size_t begin, std::size_t end, double& median_floor, double& mean_floor,
                          std::vector<double>& median_shape, std::vector<double>& mean_shape) {
        std::vector<double> floors;
        for (auto i = begin; i < end; ++i) floors.push_back(segments[i].floor_db);
        median_floor = median(floors);
        mean_floor = std::accumulate(floors.begin(), floors.end(), 0.0) / static_cast<double>(floors.size());
        median_shape.clear();
        mean_shape.clear();
        for (std::size_t band = 0; band < band_count; ++band) {
            std::vector<double> values;
            for (auto i = begin; i < end; ++i) {
                if (segments[i].has_shape) values.push_back(segments[i].shape[band]);
            }
            if (values.empty()) {
                median_shape.clear();
                mean_shape.clear();
                return;
            }
            median_shape.push_back(median(values));
            mean_shape.push_back(std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size()));
        }
    };
    double mean_before = 0;
    double mean_after = 0;
    std::vector<double> shape_before;
    std::vector<double> shape_after;
    std::vector<double> mean_shape_before;
    std::vector<double> mean_shape_after;
    side(first, boundary, result.floor_before, mean_before, shape_before, mean_shape_before);
    side(boundary, last, result.floor_after, mean_after, shape_after, mean_shape_after);
    result.floor_change = result.floor_after - result.floor_before;
    result.mean_floor_change = mean_after - mean_before;
    if (!shape_before.empty() && !shape_after.empty()) {
        result.shape_distance = shape_distance(shape_before, shape_after);
        result.mean_shape_distance = shape_distance(mean_shape_before, mean_shape_after);
    }
    return result;
}

// Averages consecutive points so a series keeps at most max_points.
void decimate(PluginSeries& series, bool keep_maximum) {
    const auto size = series.x.size();
    if (size <= max_points) return;
    const auto group = (size + max_points - 1) / max_points;
    std::vector<double> x;
    std::vector<double> y;
    for (std::size_t first = 0; first < size; first += group) {
        const auto end = std::min(size, first + group);
        double sum_x = 0;
        double sum_y = 0;
        double maximum = -std::numeric_limits<double>::infinity();
        std::size_t finite = 0;
        for (auto i = first; i < end; ++i) {
            sum_x += series.x[i];
            if (std::isfinite(series.y[i])) {
                sum_y += series.y[i];
                maximum = std::max(maximum, series.y[i]);
                ++finite;
            }
        }
        x.push_back(sum_x / static_cast<double>(end - first));
        y.push_back(finite == 0 ? std::numeric_limits<double>::quiet_NaN() : keep_maximum ? maximum : sum_y / static_cast<double>(finite));
    }
    series.x = std::move(x);
    series.y = std::move(y);
}

class NoiseFloor final : public BasicPlugin {
public:
    NoiseFloor() : BasicPlugin(make_descriptor()) {}

    [[nodiscard]] PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        if (rate <= 0) fail(ErrorCode::invalid_argument, "The input has no sample rate");
        std::vector<float> storage;
        const auto x = mono_samples(request.input.audio, storage);
        const auto sub = static_cast<std::size_t>(frames_for(sub_frame_seconds, rate));
        if (x.size() < sub) fail(ErrorCode::invalid_argument, "The selection is too short: at least 20 ms of audio is needed");
        const auto& parameters = request.parameters;
        const auto floor_threshold = parameters.number("floor_change_db");
        const auto shape_threshold = parameters.number("shape_change_db");
        const auto per_segment = static_cast<std::size_t>(std::max<long long>(1, std::llround(parameters.number("segment_s") * rate / static_cast<double>(sub))));
        const auto segment_length = per_segment * sub;

        // Log-spaced bands for the spectral shape of the quietest sub-frames.
        const auto fft_size = next_power_of_two(sub);
        Fft fft(fft_size);
        const auto window = hann(sub, false);
        const auto bin_hz = static_cast<double>(rate) / static_cast<double>(fft_size);
        const auto top = std::min(12000.0, 0.45 * rate);
        const auto bottom = std::min(150.0, top / 16);
        std::vector<std::pair<std::size_t, std::size_t>> bands;
        for (std::size_t band = 0; band < band_count; ++band) {
            const auto low = bottom * std::pow(top / bottom, static_cast<double>(band) / band_count);
            const auto high = bottom * std::pow(top / bottom, static_cast<double>(band + 1) / band_count);
            auto first = static_cast<std::size_t>(std::ceil(low / bin_hz));
            auto end = static_cast<std::size_t>(std::ceil(high / bin_hz));
            if (end <= first) {
                first = std::min(fft.bins() - 1, static_cast<std::size_t>(std::llround(std::sqrt(low * high) / bin_hz)));
                end = first + 1;
            }
            bands.emplace_back(std::min(first, fft.bins() - 1), std::min(end, fft.bins()));
        }

        // Segments: whole multiples of the sub-frame; a last partial segment is kept when at least half full.
        std::vector<Segment> segments;
        const auto total_subs = x.size() / sub;
        std::vector<double> levels;
        std::vector<std::size_t> order;
        std::vector<float> frame(fft_size, 0.0F);
        std::vector<std::complex<float>> spectrum(fft.bins());
        for (std::size_t first_sub = 0; first_sub < total_subs; first_sub += per_segment) {
            const auto count = std::min(per_segment, total_subs - first_sub);
            if (count * 2 < per_segment && !segments.empty()) break;
            if (segments.size() % 16 == 0) {
                context.check();
                context.progress(static_cast<double>(first_sub) / static_cast<double>(total_subs));
            }
            Segment segment;
            segment.begin = first_sub * sub;
            segment.end = (first_sub + count) * sub;
            levels.assign(count, 0.0);
            std::vector<bool> silent(count, false);
            for (std::size_t i = 0; i < count; ++i) {
                const auto* samples = x.data() + (first_sub + i) * sub;
                double sum = 0;
                for (std::size_t j = 0; j < sub; ++j) sum += static_cast<double>(samples[j]) * samples[j];
                silent[i] = sum == 0;
                levels[i] = amplitude_db(std::sqrt(sum / static_cast<double>(sub)), silence_dbfs);
            }
            segment.floor_db = percentile(levels, 0.10);
            order.resize(count);
            std::iota(order.begin(), order.end(), std::size_t{0});
            std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
                return levels[a] != levels[b] ? levels[a] < levels[b] : a < b;
            });
            const auto quiet = std::max<std::size_t>(1, count / 5);
            std::vector<double> band_power(band_count, 0.0);
            std::size_t used = 0;
            for (std::size_t q = 0; q < quiet; ++q) {
                const auto index = order[q];
                if (silent[index]) continue;
                const auto* samples = x.data() + (first_sub + index) * sub;
                for (std::size_t j = 0; j < sub; ++j) frame[j] = samples[j] * window[j];
                fft.forward(frame, spectrum);
                for (std::size_t band = 0; band < band_count; ++band) {
                    double sum = 0;
                    for (auto bin = bands[band].first; bin < bands[band].second; ++bin) sum += std::norm(spectrum[bin]);
                    band_power[band] += sum / static_cast<double>(bands[band].second - bands[band].first);
                }
                ++used;
            }
            if (used > 0) {
                segment.has_shape = true;
                segment.shape.resize(band_count);
                double mean = 0;
                for (std::size_t band = 0; band < band_count; ++band) {
                    segment.shape[band] = power_db(band_power[band] / static_cast<double>(used), -200);
                    mean += segment.shape[band];
                }
                mean /= band_count;
                for (auto& value : segment.shape) value -= mean;
            }
            segments.push_back(std::move(segment));
        }
        context.progress(0.95);

        const auto absolute_seconds = [&](std::uint64_t local) { return seconds(request.input.first_frame + local, rate); };
        std::vector<Comparison> comparisons(segments.size());
        std::vector<bool> candidate(segments.size(), false);
        for (std::size_t boundary = 1; boundary < segments.size(); ++boundary) {
            comparisons[boundary] = compare(segments, boundary);
            const auto& item = comparisons[boundary];
            candidate[boundary] = std::abs(item.floor_change) >= floor_threshold
                || (std::isfinite(item.shape_distance) && item.shape_distance >= shape_threshold);
        }
        // One event per run of neighbouring candidate boundaries, at the boundary with the largest mean step.
        struct Change {
            std::size_t boundary;
            double score;
        };
        std::vector<Change> changes;
        for (std::size_t boundary = 1; boundary < segments.size();) {
            if (!candidate[boundary]) {
                ++boundary;
                continue;
            }
            auto best = boundary;
            double best_strength = -1;
            for (; boundary < segments.size() && candidate[boundary]; ++boundary) {
                const auto& item = comparisons[boundary];
                auto strength = std::abs(item.mean_floor_change) / floor_threshold;
                if (std::isfinite(item.mean_shape_distance)) strength = std::max(strength, item.mean_shape_distance / shape_threshold);
                if (strength > best_strength) {
                    best_strength = strength;
                    best = boundary;
                }
            }
            const auto& item = comparisons[best];
            auto score = std::abs(item.floor_change);
            if (std::isfinite(item.shape_distance)) score = std::max(score, item.shape_distance);
            changes.push_back({best, score});
        }
        const auto change_count = changes.size();
        if (changes.size() > max_events) {
            std::stable_sort(changes.begin(), changes.end(), [](const Change& a, const Change& b) { return a.score > b.score; });
            changes.resize(max_events);
            std::sort(changes.begin(), changes.end(), [](const Change& a, const Change& b) { return a.boundary < b.boundary; });
        }

        PluginResult result;
        const auto half = segment_length / 2;
        for (const auto& change : changes) {
            const auto& item = comparisons[change.boundary];
            const auto at = segments[change.boundary].begin;
            PluginEvent event;
            event.kind = "noise_change";
            const bool floor_changed = std::abs(item.floor_change) >= floor_threshold;
            event.label = floor_changed ? "Background noise level changes by " + format_number(item.floor_change, 1) + " dB"
                                        : "Background noise spectrum changes";
            event.frames = {request.input.first_frame + (at > half ? at - half : 0), request.input.first_frame + std::min<std::uint64_t>(x.size(), at + half)};
            event.score = change.score;
            event.severity = EventSeverity::notice;
            event.detail = "Noise floor " + format_number(item.floor_before, 1) + " dBFS before, " + format_number(item.floor_after, 1)
                + " dBFS after (" + (item.floor_change >= 0 ? "+" : "") + format_number(item.floor_change, 1) + " dB); spectral shape distance "
                + (std::isfinite(item.shape_distance) ? format_number(item.shape_distance, 1) + " dB" : std::string("not measurable"))
                + "; at " + format_seconds(request.input.first_frame + at, rate) + ".";
            result.events.push_back(std::move(event));
        }

        std::vector<double> floors;
        for (const auto& segment : segments) floors.push_back(segment.floor_db);
        const auto median_floor = median(floors);
        const auto range = percentile(floors, 0.95) - percentile(floors, 0.05);
        result.metrics.push_back({"median_floor_dbfs", "Median noise floor", "dBFS", median_floor});
        result.metrics.push_back({"floor_range_db", "Noise floor range (5-95 %)", "dB", range});
        result.metrics.push_back({"change_count", "Noise changes", "", static_cast<double>(change_count)});
        result.metrics.push_back({"segment_count", "Segments", "", static_cast<double>(segments.size())});

        PluginSeries floor_series;
        floor_series.id = "noise_floor";
        floor_series.label = "Noise floor";
        floor_series.x_unit = "s";
        floor_series.y_unit = "dBFS";
        for (const auto& segment : segments) {
            floor_series.x.push_back(absolute_seconds((segment.begin + segment.end) / 2));
            floor_series.y.push_back(segment.floor_db);
        }
        decimate(floor_series, false);
        result.series.push_back(std::move(floor_series));
        if (segments.size() > 1) {
            PluginSeries shape_series;
            shape_series.id = "shape_distance";
            shape_series.label = "Noise spectrum change";
            shape_series.x_unit = "s";
            shape_series.y_unit = "dB";
            for (std::size_t boundary = 1; boundary < segments.size(); ++boundary) {
                shape_series.x.push_back(absolute_seconds(segments[boundary].begin));
                shape_series.y.push_back(comparisons[boundary].shape_distance);
            }
            decimate(shape_series, true);
            result.series.push_back(std::move(shape_series));
        }

        if (change_count == 0) {
            result.summary = "The background noise stays consistent: median floor " + format_number(median_floor, 1) + " dBFS, range "
                + format_number(range, 1) + " dB.";
        } else {
            result.summary = "The background noise changes " + std::to_string(change_count) + (change_count == 1 ? " time" : " times")
                + " (median floor " + format_number(median_floor, 1) + " dBFS).";
        }
        if (segments.size() < 2) result.notes.push_back("The selection holds a single segment: no change can be measured.");
        if (change_count > changes.size()) {
            result.notes.push_back("Only the " + std::to_string(max_events) + " strongest changes are listed.");
        }
        result.notes.push_back("The floor is the 10th percentile of 20 ms RMS levels in each segment; continuous speech or music without "
            "pauses raises it above the true background noise.");
        result.notes.push_back("A change can come from an edit, but also from a moving source, a change of room, gain riding, automatic "
            "gain control or noise reduction in the recorder; the spectral shape is measured on the quietest 20 % of each segment.");
        result.notes.push_back("Digital silence is reported at " + format_number(silence_dbfs, 0) + " dBFS.");
        context.progress(1.0);
        return result;
    }

private:
    static PluginDescriptor make_descriptor() {
        PluginDescriptor descriptor;
        descriptor.id = "cy.noise_floor";
        descriptor.version = "1.0.0";
        descriptor.kind = PluginKind::analyzer;
        descriptor.label = "Background noise consistency";
        descriptor.category = "Authenticity";
        descriptor.summary = "Tracks the level and spectrum of the background noise and flags abrupt changes.";
        descriptor.scope = PluginScope::selection;
        descriptor.parameters = {
            number("segment_s", "Segment", "s", 0.25, 10, 1, "Duration of each measured segment."),
            number("floor_change_db", "Level change", "dB", 2, 30, 6, "Noise floor change reported between neighbouring stretches."),
            number("shape_change_db", "Spectrum change", "dB", 2, 30, 6, "RMS change of the noise spectrum shape reported between neighbouring stretches."),
        };
        return descriptor;
    }
};

} // namespace

std::shared_ptr<const Plugin> make_noise_floor() {
    return std::make_shared<NoiseFloor>();
}

} // namespace cy::audio::tools
