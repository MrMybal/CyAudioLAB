#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <limits>
#include <numeric>

namespace cy::audio::tools {
namespace {

constexpr std::size_t max_events = 500;

struct Impulse {
    std::size_t onset{};     // Sample, relative to the input.
    std::size_t end{};
    double peak_dbfs{};
    double rise_ms{};
    double decay_ms{std::numeric_limits<double>::quiet_NaN()};
    double duration_ms{};
    double crest_db{};
};

PluginDescriptor make_descriptor() {
    PluginDescriptor descriptor{.id = "cy.impulses", .version = "1.0.0", .kind = PluginKind::analyzer,
        .label = "Impulsive events", .category = "Events",
        .summary = "Finds sudden impulsive sounds such as shots, impacts, door slams and clicks, and measures each one."};
    descriptor.parameters = {
        number("rise_db", "Rise", "dB", 6, 60, 20, "Minimum level rise above the preceding background."),
        number("max_rise_ms", "Rise time", "ms", 0.5, 50, 5, "Maximum time allowed for the rise."),
        number("min_interval_ms", "Minimum interval", "ms", 10, 2000, 100, "Minimum time between two detected events."),
        number("min_level_dbfs", "Minimum level", "dBFS", -80, 0, -40, "Minimum short-term level of an event."),
    };
    return descriptor;
}

class Impulses final : public BasicPlugin {
public:
    Impulses() : BasicPlugin(make_descriptor()) {}

    [[nodiscard]] PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        if (rate <= 0) fail(ErrorCode::invalid_argument, "Impulse detection needs a valid sample rate");
        std::vector<float> storage;
        std::span<const float> samples = request.input.audio.interleaved;
        if (request.input.audio.channels != 1) {
            storage = mono(request.input.audio);
            samples = storage;
        }
        const auto rise_db = request.parameters.number("rise_db");
        const auto max_rise_ms = request.parameters.number("max_rise_ms");
        const auto min_interval_ms = request.parameters.number("min_interval_ms");
        const auto min_level = request.parameters.number("min_level_dbfs");

        // 1 ms RMS envelope.
        const auto block = static_cast<std::size_t>(std::max<std::uint64_t>(frames_for(0.001, rate), 1));
        const auto blocks = samples.size() / block;
        if (blocks < 30) fail(ErrorCode::invalid_argument, "Impulse detection needs at least 30 ms of audio");
        std::vector<float> level(blocks);
        for (std::size_t index = 0; index < blocks; ++index) {
            if (index % 65536 == 0) {
                context.check();
                context.progress(0.3 * static_cast<double>(index) / static_cast<double>(blocks));
            }
            double sum = 0;
            for (std::size_t i = 0; i < block; ++i) {
                const auto value = samples[index * block + i];
                if (std::isfinite(value)) sum += static_cast<double>(value) * value;
            }
            level[index] = static_cast<float>(power_db(sum / static_cast<double>(block), -150));
        }

        const auto block_ms = 1000.0 * static_cast<double>(block) / rate;
        const auto rise_blocks = std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(max_rise_ms / block_ms)));
        const auto history = static_cast<std::size_t>(std::llround(200 / block_ms));
        const auto min_history = static_cast<std::size_t>(std::llround(20 / block_ms));
        const auto interval_blocks = static_cast<std::size_t>(std::llround(min_interval_ms / block_ms));
        const auto max_tail = static_cast<std::size_t>(std::llround(2000 / block_ms));

        std::vector<Impulse> impulses;
        bool truncated = false;
        std::vector<double> window;
        std::size_t next_allowed = 0;
        for (std::size_t index = min_history + rise_blocks; index < blocks; ++index) {
            if (index % 65536 == 0) {
                context.check();
                context.progress(0.3 + 0.7 * static_cast<double>(index) / static_cast<double>(blocks));
            }
            if (index < next_allowed || level[index] < min_level) continue;
            // Quick test against the minimum just before the rise window.
            const auto before = index - rise_blocks - 1;
            float lowest = level[before];
            for (auto i = before + 1; i < index; ++i) lowest = std::min(lowest, level[i]);
            if (level[index] - lowest < rise_db) continue;
            // Background: median of the preceding ~200 ms, ending before the rise window.
            const auto stop = index - rise_blocks;
            const auto start = stop > history ? stop - history : 0;
            if (stop - start < min_history) continue;
            window.assign(level.begin() + static_cast<std::ptrdiff_t>(start), level.begin() + static_cast<std::ptrdiff_t>(stop));
            const auto background = median(window);
            if (level[index] - background < rise_db) continue;

            // Onset: first block of the rise window that is at least half the rise above the background.
            auto onset_block = index;
            for (auto i = stop; i <= index; ++i) {
                if (level[i] - background >= rise_db / 2) {
                    onset_block = i;
                    break;
                }
            }
            // Peak envelope and decay.
            auto peak_block = index;
            const auto search_end = std::min(blocks, index + rise_blocks + 1);
            for (auto i = index; i < search_end; ++i) {
                if (level[i] > level[peak_block]) peak_block = i;
            }
            const auto peak_level = level[peak_block];
            const auto tail_end = std::min(blocks, peak_block + max_tail);
            std::size_t decay_block = 0;
            auto end_block = tail_end;
            for (auto i = peak_block + 1; i < tail_end; ++i) {
                if (!decay_block && level[i] <= peak_level - 20) decay_block = i;
                if (level[i] <= std::max(background + 3.0, static_cast<double>(peak_level) - 40.0)) {
                    end_block = i;
                    break;
                }
            }
            if (!decay_block && end_block < tail_end) decay_block = end_block;

            Impulse impulse;
            impulse.onset = onset_block * block;
            impulse.end = std::min(samples.size(), end_block * block);
            double peak = 0;
            std::size_t peak_sample = impulse.onset;
            double energy = 0;
            for (auto i = impulse.onset; i < impulse.end; ++i) {
                const auto value = std::isfinite(samples[i]) ? std::abs(static_cast<double>(samples[i])) : 0.0;
                energy += value * value;
                if (value > peak) {
                    peak = value;
                    peak_sample = i;
                }
            }
            const auto span = std::max<std::size_t>(impulse.end - impulse.onset, 1);
            const auto rms = std::sqrt(energy / static_cast<double>(span));
            impulse.peak_dbfs = amplitude_db(peak);
            impulse.rise_ms = 1000.0 * static_cast<double>(peak_sample - impulse.onset) / rate;
            if (decay_block) {
                const auto peak_centre = static_cast<double>(peak_block) + 0.5;
                impulse.decay_ms = (static_cast<double>(decay_block) + 0.5 - peak_centre) * block_ms;
            }
            impulse.duration_ms = 1000.0 * static_cast<double>(span) / rate;
            impulse.crest_db = rms > 0 ? 20 * std::log10(peak / rms) : 0.0;
            if (impulses.size() >= max_events) {
                truncated = true;
                break;
            }
            impulses.push_back(impulse);
            next_allowed = onset_block + std::max<std::size_t>(interval_blocks, 1);
        }

        PluginResult result;
        const auto first = request.input.first_frame;
        PluginTable table{.id = "impulses", .label = "Impulsive events",
            .columns = {"Event", "Time", "Peak (dBFS)", "Rise (ms)", "Decay -20 dB (ms)", "Duration (ms)", "Crest (dB)",
                "Interval (s)"}};
        std::vector<double> intervals;
        double max_peak = -std::numeric_limits<double>::infinity();
        for (std::size_t index = 0; index < impulses.size(); ++index) {
            const auto& impulse = impulses[index];
            max_peak = std::max(max_peak, impulse.peak_dbfs);
            double interval = std::numeric_limits<double>::quiet_NaN();
            if (index > 0) {
                interval = seconds(impulse.onset - impulses[index - 1].onset, rate);
                intervals.push_back(interval);
            }
            PluginEvent event;
            event.kind = "impulse";
            event.label = "Impulsive event";
            event.frames = {first + impulse.onset, first + std::max(impulse.end, impulse.onset + 1)};
            event.score = impulse.peak_dbfs;
            event.severity = EventSeverity::notice;
            event.detail = "peak " + format_number(impulse.peak_dbfs, 1) + " dBFS, rise " + format_number(impulse.rise_ms, 2)
                + " ms, decay to -20 dB " + (std::isfinite(impulse.decay_ms) ? format_number(impulse.decay_ms, 1) + " ms" : "n/a")
                + ", duration " + format_number(impulse.duration_ms, 1) + " ms, crest factor "
                + format_number(impulse.crest_db, 1) + " dB";
            result.events.push_back(std::move(event));
            table.rows.push_back({std::to_string(index + 1), format_seconds(first + impulse.onset, rate),
                format_number(impulse.peak_dbfs, 1), format_number(impulse.rise_ms, 2), format_number(impulse.decay_ms, 1),
                format_number(impulse.duration_ms, 1), format_number(impulse.crest_db, 1),
                index > 0 ? format_number(interval, 3) : std::string("-")});
        }
        result.metrics.push_back({"count", "Events", "", static_cast<double>(impulses.size()), 0.5});
        if (!impulses.empty()) result.metrics.push_back({"max_peak_dbfs", "Highest peak", "dBFS", max_peak, 0.01});
        if (impulses.size() >= 3) {
            const auto mean = std::accumulate(intervals.begin(), intervals.end(), 0.0) / static_cast<double>(intervals.size());
            double variance = 0;
            for (const auto value : intervals) variance += (value - mean) * (value - mean);
            const auto deviation = std::sqrt(variance / static_cast<double>(intervals.size()));
            result.metrics.push_back({"mean_interval_s", "Mean interval", "s", mean, 1e-4});
            if (mean > 0) result.metrics.push_back({"interval_regularity", "Interval variation", "", deviation / mean, 1e-3});
            if (mean > 0 && deviation / mean < 0.05) {
                result.notes.push_back("The events are almost evenly spaced: a mechanical or periodic source is likely.");
            }
        }
        result.tables.push_back(std::move(table));
        if (truncated) result.notes.push_back("Only the first 500 events are reported.");
        result.notes.push_back("Detection uses a 1 ms RMS envelope against the median level of the preceding 200 ms; onsets "
            "are accurate to about 1 ms.");
        result.notes.push_back("Interval variation is the coefficient of variation of the intervals (standard deviation / mean).");
        result.notes.push_back("Impulsive events are not classified: a shot, an impact and a click can look alike.");
        result.event_frame_tolerance = 2 * block;
        result.summary = impulses.empty() ? "No impulsive event found."
            : std::to_string(impulses.size()) + " impulsive event(s) found, highest peak " + format_number(max_peak, 1) + " dBFS.";
        context.progress(1.0);
        return result;
    }
};

} // namespace

std::shared_ptr<const Plugin> make_impulses() {
    return std::make_shared<Impulses>();
}

} // namespace cy::audio::tools
