#include "../common.hpp"
#include "../plugins.hpp"

#include <cydsp/analysis/LoudnessMeter.h>
#include <cydsp/analysis/TruePeakMeter.h>

#include <algorithm>
#include <limits>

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

PluginDescriptor make_descriptor() {
    PluginDescriptor descriptor{.id = "cy.loudness", .version = "1.0.0", .kind = PluginKind::analyzer,
        .label = "Loudness and true peak", .category = "Measurement",
        .summary = "Measures BS.1770 integrated, short-term and momentary loudness, loudness range and true peak."};
    descriptor.multichannel = true;
    return descriptor;
}

class Loudness final : public BasicPlugin {
public:
    Loudness() : BasicPlugin(make_descriptor()) {}

    [[nodiscard]] PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        const auto& audio = request.input.audio;
        const auto rate = audio.sample_rate;
        const auto channels = static_cast<std::size_t>(std::max(audio.channels, 0));
        if (channels == 0 || rate <= 0) fail(ErrorCode::invalid_argument, "Loudness needs audio with at least one channel");
        if (channels > 64) fail(ErrorCode::invalid_argument, "Loudness supports at most 64 channels");
        if (rate < 8000 || rate > 768000) {
            fail(ErrorCode::invalid_argument, "Loudness needs a sample rate between 8 kHz and 768 kHz");
        }
        const auto frames = audio.frame_count();
        const auto hop = static_cast<std::size_t>(std::llround(rate * 0.1));
        if (frames < static_cast<std::size_t>(std::llround(rate * 0.4))) {
            fail(ErrorCode::invalid_argument, "Loudness needs at least 400 ms of audio");
        }
        auto block = hop;
        while (block > 65536) block = (block + 1) / 2;

        PluginResult result;
        std::vector<double> weights;
        cydsp::LoudnessConfig config;
        config.maximumGatingBlocks = std::max<std::size_t>(frames / hop + 8, 16);
        if (channels > 2) {
            weights.assign(channels, 1.0);
            config.channelWeights = weights;
            result.notes.push_back("More than two channels: every channel is weighted 1.0 because the channel layout is "
                "unknown; BS.1770 surround weights and LFE exclusion are not applied.");
        }
        cydsp::LoudnessMeter<float> meter;
        check(meter.prepare(spec(rate, channels, block), config), "Loudness meter preparation");
        cydsp::TruePeakMeter<float> peak_meter;
        check(peak_meter.prepare(spec(rate, channels, block), 4, 64), "True-peak meter preparation");

        std::vector<std::vector<float>> scratch(channels, std::vector<float>(block));
        std::vector<const float*> pointers(channels);
        for (std::size_t channel = 0; channel < channels; ++channel) pointers[channel] = scratch[channel].data();

        PluginSeries short_term{.id = "short_term", .label = "Short-term loudness", .x_unit = "s", .y_unit = "LUFS"};
        PluginSeries momentary_series{.id = "momentary", .label = "Momentary loudness", .x_unit = "s", .y_unit = "LUFS"};
        double max_short = -std::numeric_limits<double>::infinity();
        double max_momentary = -std::numeric_limits<double>::infinity();
        const auto start_seconds = seconds(request.input.first_frame, rate);
        std::size_t index = 0;
        for (std::size_t position = 0; position < frames; position += block, ++index) {
            if (index % 64 == 0) {
                context.check();
                context.progress(static_cast<double>(position) / static_cast<double>(frames));
            }
            const auto length = std::min(block, frames - position);
            for (std::size_t i = 0; i < length; ++i) {
                const auto* frame = audio.interleaved.data() + (position + i) * channels;
                for (std::size_t channel = 0; channel < channels; ++channel) {
                    const auto value = frame[channel];
                    scratch[channel][i] = std::isfinite(value) ? value : 0.0F;
                }
            }
            const cydsp::AudioBlock<const float> input(pointers.data(), channels, length);
            check(meter.process(input), "Loudness measurement");
            check(peak_meter.process(input), "True-peak measurement");
            const auto levels = meter.levels();
            const auto time = start_seconds + seconds(position + length, rate);
            if (levels.momentaryReady && std::isfinite(levels.momentaryLufs)) {
                max_momentary = std::max(max_momentary, levels.momentaryLufs);
            }
            if (levels.shortTermReady && std::isfinite(levels.shortTermLufs)) {
                max_short = std::max(max_short, levels.shortTermLufs);
            }
            if (levels.momentaryReady) {
                momentary_series.x.push_back(time);
                momentary_series.y.push_back(std::isfinite(levels.momentaryLufs) && levels.momentaryLufs > -120
                    ? levels.momentaryLufs : std::numeric_limits<double>::quiet_NaN());
            }
            if (levels.shortTermReady) {
                short_term.x.push_back(time);
                short_term.y.push_back(std::isfinite(levels.shortTermLufs) && levels.shortTermLufs > -120
                    ? levels.shortTermLufs : std::numeric_limits<double>::quiet_NaN());
            }
        }
        peak_meter.flush();

        const auto integrated = meter.integratedLufs();
        if (std::isfinite(integrated)) {
            result.metrics.push_back({"integrated_lufs", "Integrated loudness", "LUFS", integrated, 0.05});
        } else {
            result.notes.push_back("Integrated loudness is not available: every block is below the -70 LUFS absolute gate.");
        }
        if (std::isfinite(max_short)) {
            result.metrics.push_back({"loudness_range_lu", "Loudness range", "LU", meter.loudnessRangeLu(), 0.05});
            result.metrics.push_back({"max_short_term_lufs", "Maximum short-term loudness", "LUFS", max_short, 0.05});
        } else {
            result.notes.push_back("The input is shorter than 3 s or silent: short-term loudness and loudness range are not available.");
        }
        if (std::isfinite(max_momentary)) {
            result.metrics.push_back({"max_momentary_lufs", "Maximum momentary loudness", "LUFS", max_momentary, 0.05});
        }
        double true_peak = 0;
        double sample_peak = 0;
        for (std::size_t channel = 0; channel < channels; ++channel) {
            true_peak = std::max(true_peak, peak_meter.truePeak(channel));
            sample_peak = std::max(sample_peak, peak_meter.samplePeak(channel));
        }
        if (sample_peak > 0) {
            result.metrics.push_back({"true_peak_dbtp", "True peak", "dBTP", amplitude_db(true_peak), 0.05});
            result.metrics.push_back({"sample_peak_dbfs", "Sample peak", "dBFS", amplitude_db(sample_peak), 0.01});
        } else {
            result.notes.push_back("The input is digital silence: no peak level is reported.");
        }
        if (true_peak > 1.0) {
            result.notes.push_back("The true peak exceeds full scale: inter-sample overs are likely on conversion or lossy encoding.");
        }

        decimate(short_term);
        decimate(momentary_series);
        if (!short_term.x.empty()) result.series.push_back(std::move(short_term));
        if (!momentary_series.x.empty()) result.series.push_back(std::move(momentary_series));
        result.notes.push_back("BS.1770 K-weighting with EBU gating and time scales; this is not a certified loudness meter.");
        result.notes.push_back("True peak is estimated with 4x windowed-sinc oversampling.");
        result.summary = std::isfinite(integrated)
            ? "Integrated loudness " + format_number(integrated, 1) + " LUFS, true peak "
                + format_number(amplitude_db(true_peak), 1) + " dBTP."
            : "Loudness below the absolute gate; peak levels measured.";
        context.progress(1.0);
        return result;
    }
};

} // namespace

std::shared_ptr<const Plugin> make_loudness() {
    return std::make_shared<Loudness>();
}

} // namespace cy::audio::tools
