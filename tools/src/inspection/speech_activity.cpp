#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <limits>

namespace cy::audio::tools {
namespace {

constexpr std::size_t max_points = 4000;
constexpr std::size_t max_events = 500;
constexpr double flatness_limit = 0.5;

PluginDescriptor make_descriptor() {
    PluginDescriptor descriptor{.id = "cy.speech_activity", .version = "1.0.0", .kind = PluginKind::analyzer,
        .label = "Speech activity", .category = "Speech",
        .summary = "Finds the passages that contain speech from the speech-band energy above the noise floor."};
    descriptor.parameters = {
        number("threshold_db", "Threshold", "dB", 3, 30, 9, "Speech-band level above the adaptive noise floor."),
        number("min_speech_ms", "Minimum speech", "ms", 50, 2000, 200, "Shorter passages are discarded."),
        number("hangover_ms", "Hangover", "ms", 0, 1000, 250, "Pauses shorter than this are kept inside a passage."),
    };
    return descriptor;
}

struct Segment {
    std::size_t first{}; // Frame indices, inclusive first, exclusive last.
    std::size_t last{};
};

class SpeechActivity final : public BasicPlugin {
public:
    SpeechActivity() : BasicPlugin(make_descriptor()) {}

    [[nodiscard]] PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        if (rate < 4000) fail(ErrorCode::invalid_argument, "Speech activity needs a sample rate of at least 4 kHz");
        std::vector<float> storage;
        std::span<const float> samples = request.input.audio.interleaved;
        if (request.input.audio.channels != 1) {
            storage = mono(request.input.audio);
            samples = storage;
        }
        const auto threshold = request.parameters.number("threshold_db");
        const auto min_speech_ms = request.parameters.number("min_speech_ms");
        const auto hangover_ms = request.parameters.number("hangover_ms");

        // 20 ms frames, zero-padded to a power of two.
        const auto hop = static_cast<std::size_t>(frames_for(0.02, rate));
        const auto fft_size = next_power_of_two(hop);
        const auto frames = samples.size() / hop;
        if (frames < 5) fail(ErrorCode::invalid_argument, "Speech activity needs at least 100 ms of audio");
        Fft fft(fft_size);
        const auto window = hann(hop, false);
        double window_energy = 0;
        for (const auto value : window) window_energy += static_cast<double>(value) * value;
        const auto bin_hz = static_cast<double>(rate) / static_cast<double>(fft_size);
        const auto low_bin = std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(300 / bin_hz)));
        const auto high_bin = std::min(fft_size / 2 - 1, static_cast<std::size_t>(std::floor(std::min(3400.0, rate * 0.475) / bin_hz)));
        if (high_bin <= low_bin) fail(ErrorCode::invalid_argument, "Speech activity needs the 300-3400 Hz band");

        std::vector<float> frame(fft_size, 0.0F);
        std::vector<std::complex<float>> bins(fft.bins());
        std::vector<double> energy(frames);
        std::vector<float> flatness(frames);
        for (std::size_t index = 0; index < frames; ++index) {
            if (index % 256 == 0) {
                context.check();
                context.progress(0.8 * static_cast<double>(index) / static_cast<double>(frames));
            }
            for (std::size_t i = 0; i < hop; ++i) {
                const auto value = samples[index * hop + i];
                frame[i] = (std::isfinite(value) ? value : 0.0F) * window[i];
            }
            fft.forward(frame, bins);
            double sum = 0;
            double log_sum = 0;
            for (auto bin = low_bin; bin <= high_bin; ++bin) {
                const auto power = std::norm(bins[bin]) / window_energy + 1e-20;
                sum += power;
                log_sum += std::log(power);
            }
            const auto count = static_cast<double>(high_bin - low_bin + 1);
            const auto mean = sum / count;
            // Mean square of the band (one-sided bins counted twice).
            energy[index] = power_db(2 * sum / static_cast<double>(fft_size), -120);
            flatness[index] = static_cast<float>(std::exp(log_sum / count) / mean);
        }

        // Adaptive noise floor: 10th percentile of the band level over an 8 s window, every 0.5 s, interpolated.
        const auto span = std::size_t{400};
        const auto step = std::size_t{25};
        std::vector<double> anchors;
        std::vector<double> part;
        for (std::size_t centre = 0; centre < frames + step; centre += step) {
            const auto position = std::min(centre, frames - 1);
            const auto begin = position > span / 2 ? position - span / 2 : 0;
            const auto end = std::min(frames, position + span / 2 + 1);
            part.assign(energy.begin() + static_cast<std::ptrdiff_t>(begin), energy.begin() + static_cast<std::ptrdiff_t>(end));
            anchors.push_back(percentile(part, 0.1));
            if (position == frames - 1) break;
        }
        std::vector<double> activity(frames);
        for (std::size_t index = 0; index < frames; ++index) {
            const auto anchor = index / step;
            const auto fraction = static_cast<double>(index % step) / static_cast<double>(step);
            const auto a = anchors[std::min(anchor, anchors.size() - 1)];
            const auto b = anchors[std::min(anchor + 1, anchors.size() - 1)];
            activity[index] = energy[index] - (a + (b - a) * fraction);
        }

        // Runs of weak activity that contain at least one strong, non-flat frame.
        std::vector<Segment> runs;
        for (std::size_t index = 0; index < frames;) {
            if (activity[index] < threshold - 3) {
                ++index;
                continue;
            }
            auto last = index;
            bool strong = false;
            while (last < frames && activity[last] >= threshold - 3) {
                strong = strong || (activity[last] >= threshold && flatness[last] < flatness_limit);
                ++last;
            }
            if (strong) runs.push_back({index, last});
            index = last;
        }
        const auto frame_ms = 1000.0 * static_cast<double>(hop) / rate;
        const auto hangover = static_cast<std::size_t>(std::llround(hangover_ms / frame_ms));
        std::vector<Segment> merged;
        for (const auto& run : runs) {
            if (!merged.empty() && run.first - merged.back().last <= hangover) {
                merged.back().last = run.last;
            } else {
                merged.push_back(run);
            }
        }
        const auto min_frames = static_cast<std::size_t>(std::ceil(min_speech_ms / frame_ms - 1e-9));
        std::erase_if(merged, [&](const Segment& segment) { return segment.last - segment.first < min_frames; });

        PluginResult result;
        const auto first = request.input.first_frame;
        std::uint64_t speech_frames = 0;
        for (const auto& segment : merged) {
            const auto begin = segment.first * hop;
            const auto end = std::min(samples.size(), segment.last * hop);
            speech_frames += end - begin;
            if (result.events.size() >= max_events) continue;
            double sum = 0;
            for (auto i = segment.first; i < segment.last; ++i) sum += activity[i];
            PluginEvent event;
            event.kind = "speech";
            event.label = "Speech";
            event.frames = {first + begin, first + end};
            event.score = sum / static_cast<double>(segment.last - segment.first);
            event.severity = EventSeverity::info;
            event.detail = "duration " + format_number(seconds(end - begin, rate), 2) + " s, mean "
                + format_number(event.score, 1) + " dB above the noise floor";
            result.events.push_back(std::move(event));
        }
        const auto total = seconds(speech_frames, rate);
        result.metrics.push_back({"speech_seconds", "Speech duration", "s", total, 1e-3});
        result.metrics.push_back({"speech_ratio", "Speech ratio", "%",
            100.0 * static_cast<double>(speech_frames) / static_cast<double>(samples.size()), 0.01});
        result.metrics.push_back({"segments", "Speech passages", "", static_cast<double>(merged.size()), 0.5});

        // Series: activity per frame, reduced to the maximum of each group.
        PluginSeries series{.id = "activity", .label = "Speech-band level above the noise floor", .x_unit = "s", .y_unit = "dB"};
        const auto group = (frames + max_points - 1) / max_points;
        const auto start_seconds = seconds(first, rate);
        for (std::size_t index = 0; index < frames; index += group) {
            const auto end = std::min(frames, index + group);
            double peak = -std::numeric_limits<double>::infinity();
            for (auto i = index; i < end; ++i) peak = std::max(peak, activity[i]);
            series.x.push_back(start_seconds + seconds((index + end) * hop / 2, rate));
            series.y.push_back(peak);
        }
        result.series.push_back(std::move(series));

        if (merged.size() > max_events) result.notes.push_back("Only the first 500 passages are listed as events.");
        result.notes.push_back("The detector uses 300-3400 Hz energy above an adaptive noise floor and spectral flatness: it "
            "does not recognise speech and can be triggered by music, tonal or impulsive sounds.");
        result.notes.push_back("The noise floor is the 10th percentile of the band level over 8 s: continuous speech without "
            "pauses for several seconds raises the floor and can shorten the passages found.");
        result.event_frame_tolerance = hop;
        result.summary = std::to_string(merged.size()) + " speech passage(s), " + format_number(total, 1) + " s in total ("
            + format_number(result.metrics[1].value, 1) + " %).";
        context.progress(1.0);
        return result;
    }
};

} // namespace

std::shared_ptr<const Plugin> make_speech_activity() {
    return std::make_shared<SpeechActivity>();
}

} // namespace cy::audio::tools
