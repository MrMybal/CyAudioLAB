#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <limits>
#include <optional>

namespace cy::audio::tools {
namespace {

constexpr std::size_t max_points = 4000;
constexpr std::size_t max_rows = 1000;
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

std::size_t previous_power_of_two(std::size_t value) {
    std::size_t result = 1;
    while (result * 2 <= value) result *= 2;
    return result;
}

// Averaged power spectrum of a span of samples, scaled so that (2 / fft) * sum over a band of interior bins is the
// mean square of the band.
struct BandSpectrum {
    std::vector<double> power;
    std::size_t frames{};
};

class Analyzer {
public:
    Analyzer(std::size_t fft_size, int rate) : fft_(fft_size), window_(hann(fft_size, false)), rate_(rate),
        frame_(fft_size), bins_(fft_.bins()) {}

    [[nodiscard]] std::size_t size() const { return fft_.size(); }
    [[nodiscard]] double bin_hz() const { return static_cast<double>(rate_) / static_cast<double>(fft_.size()); }

    // Frames hop by half the FFT; a span shorter than the FFT is zero-padded and its scale corrected.
    BandSpectrum measure(std::span<const float> samples, std::size_t first_bin, std::size_t last_bin, PluginContext& context,
        std::vector<std::pair<std::size_t, double>>* dominant = nullptr) {
        BandSpectrum result;
        result.power.assign(bins_.size(), 0.0);
        if (samples.empty()) return result;
        const auto size = fft_.size();
        const auto hop = size / 2;
        for (std::size_t start = 0;; start += hop) {
            if (result.frames % 64 == 0) context.check();
            const auto available = std::min(size, samples.size() - start);
            double used_energy = 0;
            for (std::size_t i = 0; i < size; ++i) {
                const auto value = i < available ? samples[start + i] : 0.0F;
                frame_[i] = (std::isfinite(value) ? value : 0.0F) * window_[i];
                if (i < available) used_energy += static_cast<double>(window_[i]) * window_[i];
            }
            fft_.forward(frame_, bins_);
            const auto scale = 1.0 / std::max(used_energy, 1e-12);
            std::size_t best = first_bin;
            double best_power = -1;
            for (std::size_t bin = 0; bin < bins_.size(); ++bin) {
                const auto power = std::norm(bins_[bin]) * scale;
                result.power[bin] += power;
                if (bin >= first_bin && bin <= last_bin && power > best_power) {
                    best_power = power;
                    best = bin;
                }
            }
            ++result.frames;
            if (dominant) dominant->emplace_back(start + std::min(size, samples.size() - start) / 2,
                best_power > 1e-20 ? static_cast<double>(best) * bin_hz() : nan);
            if (start + size >= samples.size()) break;
        }
        for (auto& value : result.power) value /= static_cast<double>(result.frames);
        return result;
    }

private:
    Fft fft_;
    std::vector<float> window_;
    int rate_{};
    std::vector<float> frame_;
    std::vector<std::complex<float>> bins_;
};

struct Measurement {
    std::uint64_t begin{}; // Absolute frames.
    std::uint64_t end{};
    FrequencyBand band;
    double energy_dbfs{nan};
    double peak_hz{nan};
    double centroid_hz{nan};
    double bandwidth_hz{nan};
    double duration_s{};
    double snr_db{nan};
};

double band_power(const std::vector<double>& power, std::size_t first_bin, std::size_t last_bin, std::size_t fft) {
    double sum = 0;
    for (auto bin = first_bin; bin <= last_bin; ++bin) {
        const auto weight = bin == 0 || bin == power.size() - 1 ? 1.0 : 2.0;
        sum += weight * power[bin];
    }
    return sum / static_cast<double>(fft);
}

PluginDescriptor make_descriptor() {
    PluginDescriptor descriptor{.id = "cy.region_measure", .version = "1.0.0", .kind = PluginKind::analyzer,
        .label = "Region measurement", .category = "Measurement",
        .summary = "Measures energy, peak frequency, centroid, bandwidth and signal-to-noise ratio of a time-frequency region."};
    descriptor.uses_band = true;
    descriptor.requires_band = true;
    descriptor.uses_regions = true;
    return descriptor;
}

class RegionMeasure final : public BasicPlugin {
public:
    RegionMeasure() : BasicPlugin(make_descriptor()) {}

    [[nodiscard]] PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        if (rate <= 0) fail(ErrorCode::invalid_argument, "Region measurement needs a valid sample rate");
        std::vector<float> storage;
        std::span<const float> samples = request.input.audio.interleaved;
        if (request.input.audio.channels != 1) {
            storage = mono(request.input.audio);
            samples = storage;
        }
        const auto first = request.input.first_frame;
        const auto input_end = first + samples.size();
        if (samples.empty()) fail(ErrorCode::invalid_argument, "Region measurement needs audio");

        PluginResult result;
        std::vector<TimeFrequencyRegion> regions;
        if (request.regions.empty()) {
            if (!request.band) fail(ErrorCode::invalid_argument, "Region measurement needs a frequency band");
            regions.push_back({{first, input_end}, *request.band});
        } else {
            std::size_t outside = 0;
            for (const auto& region : request.regions) {
                const auto begin = std::max(region.frames.begin, first);
                const auto end = std::min(region.frames.end, input_end);
                if (end <= begin) {
                    ++outside;
                    continue;
                }
                regions.push_back({{begin, end}, region.band});
            }
            if (outside) result.notes.push_back(std::to_string(outside) + " region(s) outside the analysed range were ignored.");
            if (regions.empty()) fail(ErrorCode::invalid_argument, "No region overlaps the analysed range");
        }

        const auto nyquist = rate / 2.0;
        const auto cap = previous_power_of_two(static_cast<std::size_t>(rate) / 5);
        PluginSeries dominant{.id = "dominant", .label = "Dominant frequency", .x_unit = "s", .y_unit = "Hz",
            .display = SeriesDisplay::track};
        std::vector<Measurement> measurements;
        bool silent = false;
        for (std::size_t index = 0; index < regions.size(); ++index) {
            context.check();
            context.progress(static_cast<double>(index) / static_cast<double>(regions.size()));
            const auto& region = regions[index];
            const auto low = std::clamp(std::min(region.band.low_hz, region.band.high_hz), 0.0, nyquist);
            const auto high = std::clamp(std::max(region.band.low_hz, region.band.high_hz), 0.0, nyquist);
            if (!(high > low)) fail(ErrorCode::invalid_argument, "The region band is empty or outside the measurable range");
            const auto begin = static_cast<std::size_t>(region.frames.begin - first);
            const auto end = static_cast<std::size_t>(region.frames.end - first);
            const auto length = end - begin;
            const auto fft_size = std::clamp(previous_power_of_two(length), std::size_t{256}, std::max<std::size_t>(cap, 256));
            Analyzer analyzer(fft_size, rate);
            const auto bin_hz = analyzer.bin_hz();
            auto first_bin = static_cast<std::size_t>(std::ceil(low / bin_hz));
            auto last_bin = std::min(fft_size / 2, static_cast<std::size_t>(std::floor(high / bin_hz)));
            if (last_bin < first_bin) {
                first_bin = last_bin = std::min(fft_size / 2, static_cast<std::size_t>(std::llround((low + high) / 2 / bin_hz)));
            }
            std::vector<std::pair<std::size_t, double>> frames;
            const auto inside = analyzer.measure(samples.subspan(begin, length), first_bin, last_bin, context, &frames);
            if (!dominant.x.empty()) {
                dominant.x.push_back(dominant.x.back());
                dominant.y.push_back(nan);
            }
            for (const auto& [centre, hz] : frames) {
                dominant.x.push_back(seconds(region.frames.begin + centre, rate));
                dominant.y.push_back(hz);
            }

            Measurement measurement;
            measurement.begin = region.frames.begin;
            measurement.end = region.frames.end;
            measurement.band = {low, high};
            measurement.duration_s = seconds(length, rate);
            const auto mean_square = band_power(inside.power, first_bin, last_bin, fft_size);
            measurement.energy_dbfs = power_db(mean_square);
            if (mean_square > 1e-20) {
                auto peak = first_bin;
                double weighted = 0;
                double sum = 0;
                for (auto bin = first_bin; bin <= last_bin; ++bin) {
                    if (inside.power[bin] > inside.power[peak]) peak = bin;
                    weighted += inside.power[bin] * static_cast<double>(bin) * bin_hz;
                    sum += inside.power[bin];
                }
                double peak_hz = static_cast<double>(peak) * bin_hz;
                if (peak > 0 && peak + 1 < inside.power.size()) {
                    const auto a = std::log(std::max(inside.power[peak - 1], 1e-300));
                    const auto b = std::log(std::max(inside.power[peak], 1e-300));
                    const auto c = std::log(std::max(inside.power[peak + 1], 1e-300));
                    const auto curvature = a - 2 * b + c;
                    if (curvature < 0) peak_hz += std::clamp(0.5 * (a - c) / curvature, -0.5, 0.5) * bin_hz;
                }
                measurement.peak_hz = std::clamp(peak_hz, low, high);
                measurement.centroid_hz = sum > 0 ? weighted / sum : nan;
                // -10 dB width around the peak, interpolated in linear power, limited to the band.
                const auto limit = inside.power[peak] / 10;
                double lower = low;
                for (auto bin = peak; bin > first_bin; --bin) {
                    if (inside.power[bin - 1] < limit) {
                        const auto fraction = (inside.power[bin] - limit) / (inside.power[bin] - inside.power[bin - 1]);
                        lower = (static_cast<double>(bin) - fraction) * bin_hz;
                        break;
                    }
                }
                double upper = high;
                for (auto bin = peak; bin < last_bin; ++bin) {
                    if (inside.power[bin + 1] < limit) {
                        const auto fraction = (inside.power[bin] - limit) / (inside.power[bin] - inside.power[bin + 1]);
                        upper = (static_cast<double>(bin) + fraction) * bin_hz;
                        break;
                    }
                }
                measurement.bandwidth_hz = std::max(0.0, std::min(upper, high) - std::max(lower, low));
            } else {
                silent = true;
            }

            // Same band outside the region, in the rest of the analysed input.
            double outside_sum = 0;
            std::size_t outside_frames = 0;
            for (const auto part : {samples.subspan(0, begin), samples.subspan(end)}) {
                if (part.size() < fft_size / 2) continue;
                const auto spectrum = analyzer.measure(part, first_bin, last_bin, context);
                outside_sum += band_power(spectrum.power, first_bin, last_bin, fft_size) * static_cast<double>(spectrum.frames);
                outside_frames += spectrum.frames;
            }
            if (outside_frames > 0 && mean_square > 1e-20) {
                const auto outside_power = outside_sum / static_cast<double>(outside_frames);
                measurement.snr_db = outside_power > 1e-30 ? 10 * std::log10(mean_square / outside_power) : nan;
            }
            measurements.push_back(measurement);
        }

        const auto& primary = measurements.front();
        const auto add = [&](const char* id, const char* label, const char* unit, double value, double tolerance) {
            if (std::isfinite(value)) result.metrics.push_back({id, label, unit, value, tolerance});
        };
        add("energy_dbfs", "Band energy", "dBFS", primary.energy_dbfs, 0.01);
        add("peak_hz", "Peak frequency", "Hz", primary.peak_hz, 0.01);
        add("centroid_hz", "Spectral centroid", "Hz", primary.centroid_hz, 0.01);
        add("bandwidth_hz", "Bandwidth (-10 dB)", "Hz", primary.bandwidth_hz, 0.01);
        add("duration_s", "Duration", "s", primary.duration_s, 1e-6);
        add("snr_db", "Signal-to-noise ratio", "dB", primary.snr_db, 0.01);

        PluginTable table{.id = "regions", .label = "Regions",
            .columns = {"Region", "Start", "End", "Band (Hz)", "Energy (dBFS)", "Peak (Hz)", "Centroid (Hz)",
                "Bandwidth (Hz)", "Duration (s)", "SNR (dB)"}};
        for (std::size_t index = 0; index < measurements.size() && index < max_rows; ++index) {
            const auto& item = measurements[index];
            table.rows.push_back({std::to_string(index + 1), format_seconds(item.begin, rate), format_seconds(item.end, rate),
                format_number(item.band.low_hz, 0) + " - " + format_number(item.band.high_hz, 0),
                format_number(item.energy_dbfs, 1), format_number(item.peak_hz, 1), format_number(item.centroid_hz, 1),
                format_number(item.bandwidth_hz, 1), format_number(item.duration_s, 3), format_number(item.snr_db, 1)});
        }
        result.tables.push_back(std::move(table));
        if (measurements.size() > max_rows) result.notes.push_back("Only the first 1000 regions are listed.");
        decimate(dominant);
        result.series.push_back(std::move(dominant));

        if (silent) result.notes.push_back("A region has no energy in its band: its frequencies are not reported.");
        if (!std::isfinite(primary.snr_db)) {
            result.notes.push_back("No signal-to-noise ratio: the analysed range has no audio outside the region to compare with.");
        } else {
            result.notes.push_back("The signal-to-noise ratio compares the band inside the region with the same band in the rest "
                "of the analysed range, which may contain other events.");
        }
        result.notes.push_back("Band energy is the RMS level of the band in dBFS (a full-scale sine reads -3 dBFS).");
        result.summary = "Region of " + format_number(primary.duration_s, 3) + " s: band energy "
            + format_number(primary.energy_dbfs, 1) + " dBFS"
            + (std::isfinite(primary.peak_hz) ? ", peak at " + format_number(primary.peak_hz, 1) + " Hz." : ".");
        context.progress(1.0);
        return result;
    }
};

} // namespace

std::shared_ptr<const Plugin> make_region_measure() {
    return std::make_shared<RegionMeasure>();
}

} // namespace cy::audio::tools
