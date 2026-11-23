#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace cy::audio::tools {
namespace {

constexpr double level_range_db = 120; // Levels are clamped this far below the highest band.
constexpr double cutoff_drop_db = 10;

std::span<const float> mono_samples(const AudioView& audio, std::vector<float>& storage) {
    if (audio.channels <= 1) return audio.interleaved;
    storage = mono(audio);
    return storage;
}

// Welch power spectral density (Hann, 50 % overlap), digital silence excluded.
struct Spectrum {
    std::vector<double> power;
    std::size_t fft{};
    int rate{};
    [[nodiscard]] double bin_hz() const { return static_cast<double>(rate) / static_cast<double>(fft); }
    [[nodiscard]] double nyquist() const { return rate / 2.0; }
    // Mean power of the bins in [low, high); the nearest bin when the range holds none.
    [[nodiscard]] double mean(double low_hz, double high_hz) const {
        const auto last = power.size() - 1;
        const auto first = static_cast<std::size_t>(std::clamp(std::ceil(low_hz / bin_hz()), 0.0, static_cast<double>(last)));
        auto end = static_cast<std::size_t>(std::clamp(std::ceil(high_hz / bin_hz()), 0.0, static_cast<double>(last + 1)));
        if (end <= first) {
            const auto nearest = static_cast<std::size_t>(std::clamp(std::round(std::sqrt(std::max(low_hz, 1e-9) * high_hz) / bin_hz()), 0.0,
                static_cast<double>(last)));
            return power[nearest];
        }
        double sum = 0;
        for (auto i = first; i < end; ++i) sum += power[i];
        return sum / static_cast<double>(end - first);
    }
};

Spectrum welch(std::span<const float> x, int rate, PluginContext& context, double p0, double p1) {
    Spectrum result;
    result.rate = rate;
    std::size_t fft = 8192;
    while (fft > x.size() && fft > 256) fft /= 2;
    if (x.size() < fft) fail(ErrorCode::invalid_argument, "The selection is too short: at least 256 samples are needed");
    result.fft = fft;
    const auto hop = fft / 2;
    Fft transform(fft);
    const auto window = hann(fft, false);
    double energy = 0;
    for (const auto value : window) energy += static_cast<double>(value) * value;
    std::vector<float> frame(fft);
    std::vector<std::complex<float>> bins(transform.bins());
    result.power.assign(transform.bins(), 0.0);
    const auto count = 1 + (x.size() - fft) / hop;
    std::size_t used = 0;
    for (std::size_t index = 0; index < count; ++index) {
        if (index % 64 == 0) {
            context.check();
            context.progress(p0 + (p1 - p0) * static_cast<double>(index) / static_cast<double>(count));
        }
        const auto* first = x.data() + index * hop;
        bool silent = true;
        for (std::size_t i = 0; i < fft; ++i) {
            frame[i] = first[i] * window[i];
            if (first[i] != 0) silent = false;
        }
        if (silent) continue;
        transform.forward(frame, bins);
        for (std::size_t bin = 0; bin < bins.size(); ++bin) result.power[bin] += std::norm(bins[bin]);
        ++used;
    }
    if (used == 0) fail(ErrorCode::invalid_argument, "The selection holds only digital silence");
    for (auto& value : result.power) value /= energy * static_cast<double>(used);
    return result;
}

struct Bands {
    std::vector<double> centres;
    std::vector<double> levels; // dB.
};

// Fractional-octave bands centred on 1000 * 2^(i / per_octave), from 20 Hz to the Nyquist frequency.
Bands bands(const Spectrum& spectrum, int per_octave, double nyquist) {
    Bands result;
    const auto half = std::pow(2.0, 0.5 / per_octave);
    const auto lowest = std::max(20.0, 2 * spectrum.bin_hz());
    const auto first = static_cast<int>(std::ceil(per_octave * std::log2(lowest / 1000)));
    for (int i = first;; ++i) {
        const auto centre = 1000 * std::pow(2.0, static_cast<double>(i) / per_octave);
        if (centre * half > nyquist) break;
        result.centres.push_back(centre);
        result.levels.push_back(power_db(spectrum.mean(centre / half, centre * half), -300));
    }
    return result;
}

void clamp_levels(std::vector<double>& levels) {
    if (levels.empty()) return;
    const auto floor = *std::max_element(levels.begin(), levels.end()) - level_range_db;
    for (auto& level : levels) level = std::max(level, floor);
}

struct Shape {
    double centroid{};
    double rolloff{};
    double low_cutoff{};
    double high_cutoff{};
    bool low_found{};
    bool high_found{};
};

double interpolate_log(double f0, double l0, double f1, double l1, double target) {
    const auto t = l1 != l0 ? std::clamp((target - l0) / (l1 - l0), 0.0, 1.0) : 0.0;
    return std::exp(std::log(f0) + t * (std::log(f1) - std::log(f0)));
}

Shape shape(const Spectrum& spectrum) {
    Shape result;
    const auto bin_hz = spectrum.bin_hz();
    const auto first = static_cast<std::size_t>(std::ceil(20 / bin_hz));
    double total = 0;
    double weighted = 0;
    for (auto i = first; i < spectrum.power.size(); ++i) {
        total += spectrum.power[i];
        weighted += spectrum.power[i] * static_cast<double>(i) * bin_hz;
    }
    result.centroid = total > 0 ? weighted / total : 0;
    double cumulative = 0;
    result.rolloff = spectrum.nyquist();
    for (auto i = first; i < spectrum.power.size(); ++i) {
        cumulative += spectrum.power[i];
        if (cumulative >= 0.95 * total) {
            result.rolloff = static_cast<double>(i) * bin_hz;
            break;
        }
    }
    // -10 dB points around the plateau, on 1/12-octave bands independent of the displayed resolution.
    auto analysis = bands(spectrum, 12, spectrum.nyquist());
    clamp_levels(analysis.levels);
    const auto count = analysis.centres.size();
    result.low_cutoff = count ? analysis.centres.front() : 20;
    result.high_cutoff = spectrum.nyquist();
    if (count < 2) return result;
    std::vector<double> plateau;
    std::size_t start = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (analysis.centres[i] >= 200 && analysis.centres[i] <= 4000) {
            plateau.push_back(analysis.levels[i]);
            if (plateau.size() == 1 || analysis.levels[i] > analysis.levels[start]) start = i;
        }
    }
    if (plateau.size() < 3) {
        plateau = analysis.levels;
        start = static_cast<std::size_t>(std::max_element(analysis.levels.begin(), analysis.levels.end()) - analysis.levels.begin());
    }
    const auto target = median(plateau) - cutoff_drop_db;
    for (auto i = start; i-- > 0;) {
        if (analysis.levels[i] < target) {
            result.low_cutoff = interpolate_log(analysis.centres[i], analysis.levels[i], analysis.centres[i + 1], analysis.levels[i + 1], target);
            result.low_found = true;
            break;
        }
    }
    for (auto i = start + 1; i < count; ++i) {
        if (analysis.levels[i] < target) {
            result.high_cutoff = interpolate_log(analysis.centres[i - 1], analysis.levels[i - 1], analysis.centres[i], analysis.levels[i], target);
            result.high_found = true;
            break;
        }
    }
    return result;
}

// Level of the 1-4 kHz range, used to align spectra.
double reference_level(const Spectrum& spectrum) {
    const auto high = std::min(4000.0, spectrum.nyquist());
    const auto low = std::min(1000.0, high / 2);
    return power_db(spectrum.mean(low, high), -300);
}

class Ltas final : public BasicPlugin {
public:
    Ltas() : BasicPlugin(make_descriptor()) {}

    [[nodiscard]] PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        if (rate <= 0) fail(ErrorCode::invalid_argument, "The input has no sample rate");
        std::vector<float> storage;
        const auto x = mono_samples(request.input.audio, storage);
        const auto& parameters = request.parameters;
        const auto& resolution = parameters.choice("resolution");
        const int per_octave = resolution == "third_octave" ? 3 : resolution == "fine" ? 24 : 6;
        const bool normalize = parameters.flag("normalize");
        const bool with_reference = request.reference.has_value() && request.reference->audio.frame_count() > 0;

        const auto evidence = welch(x, rate, context, 0.0, with_reference ? 0.5 : 0.95);
        auto evidence_bands = bands(evidence, per_octave, evidence.nyquist());
        const auto evidence_offset = normalize ? reference_level(evidence) : 0.0;
        for (auto& level : evidence_bands.levels) level -= evidence_offset;
        clamp_levels(evidence_bands.levels);
        const auto evidence_shape = shape(evidence);

        PluginResult result;
        result.metrics.push_back({"centroid_hz", "Spectral centroid", "Hz", evidence_shape.centroid});
        result.metrics.push_back({"rolloff_95_hz", "95 % roll-off", "Hz", evidence_shape.rolloff});
        result.metrics.push_back({"low_cutoff_hz", "Low cutoff (-10 dB)", "Hz", evidence_shape.low_cutoff});
        result.metrics.push_back({"high_cutoff_hz", "High cutoff (-10 dB)", "Hz", evidence_shape.high_cutoff});
        const auto unit = "dB";

        PluginSeries evidence_series;
        evidence_series.id = "evidence_ltas";
        evidence_series.label = "Evidence long-term spectrum";
        evidence_series.x_unit = "Hz";
        evidence_series.y_unit = unit;
        evidence_series.x = evidence_bands.centres;
        evidence_series.y = evidence_bands.levels;
        result.series.push_back(std::move(evidence_series));

        PluginTable table;
        table.id = "band_levels";
        table.label = "Band levels";
        if (!with_reference) {
            table.columns = {"Centre (Hz)", std::string("Evidence (") + unit + ")"};
            for (std::size_t i = 0; i < evidence_bands.centres.size(); ++i) {
                table.rows.push_back({format_number(evidence_bands.centres[i], 0), format_number(evidence_bands.levels[i], 1)});
            }
            result.tables.push_back(std::move(table));
            result.summary = "The long-term spectrum has its centroid at " + format_number(evidence_shape.centroid, 0) + " Hz and its -10 dB "
                "limits at " + format_number(evidence_shape.low_cutoff, 0) + " and " + format_number(evidence_shape.high_cutoff, 0) + " Hz.";
            add_notes(result, evidence_shape, normalize, false);
            context.progress(1.0);
            return result;
        }

        // Reference recording, at the evidence sample rate.
        const auto& reference = *request.reference;
        std::vector<float> reference_storage;
        std::span<const float> y;
        AudioBuffer resampled;
        if (reference.audio.sample_rate != rate) {
            if (reference.audio.sample_rate <= 0) fail(ErrorCode::invalid_argument, "The reference has no sample rate");
            resampled = cy::audio::resample(reference.audio, rate);
            y = mono_samples(resampled.view(), reference_storage);
        } else {
            y = mono_samples(reference.audio, reference_storage);
        }
        context.check();
        const auto reference_spectrum = welch(y, rate, context, 0.5, 0.95);
        // The reference is read on the evidence band centres.
        Bands reference_bands;
        reference_bands.centres = evidence_bands.centres;
        const auto half = std::pow(2.0, 0.5 / per_octave);
        for (const auto centre : evidence_bands.centres) {
            reference_bands.levels.push_back(power_db(reference_spectrum.mean(centre / half, centre * half), -300));
        }
        const auto reference_offset = normalize ? reference_level(reference_spectrum) : 0.0;
        for (auto& level : reference_bands.levels) level -= reference_offset;
        clamp_levels(reference_bands.levels);

        const auto count = evidence_bands.centres.size();
        std::vector<double> difference(count);
        double sum_squares = 0;
        double max_deviation = 0;
        double max_deviation_hz = count ? evidence_bands.centres.front() : 0;
        double mean_e = 0;
        double mean_r = 0;
        for (std::size_t i = 0; i < count; ++i) {
            difference[i] = evidence_bands.levels[i] - reference_bands.levels[i];
            sum_squares += difference[i] * difference[i];
            if (std::abs(difference[i]) > std::abs(max_deviation)) {
                max_deviation = difference[i];
                max_deviation_hz = evidence_bands.centres[i];
            }
            mean_e += evidence_bands.levels[i];
            mean_r += reference_bands.levels[i];
        }
        const auto n = static_cast<double>(std::max<std::size_t>(count, 1));
        mean_e /= n;
        mean_r /= n;
        double covariance = 0;
        double variance_e = 0;
        double variance_r = 0;
        for (std::size_t i = 0; i < count; ++i) {
            covariance += (evidence_bands.levels[i] - mean_e) * (reference_bands.levels[i] - mean_r);
            variance_e += (evidence_bands.levels[i] - mean_e) * (evidence_bands.levels[i] - mean_e);
            variance_r += (reference_bands.levels[i] - mean_r) * (reference_bands.levels[i] - mean_r);
        }
        const auto rms = std::sqrt(sum_squares / n);
        const auto correlation = variance_e > 0 && variance_r > 0 ? covariance / std::sqrt(variance_e * variance_r) : (rms == 0 ? 1.0 : 0.0);
        result.metrics.push_back({"rms_difference_db", "RMS difference", "dB", rms});
        result.metrics.push_back({"correlation", "Spectral correlation", "", correlation});
        result.metrics.push_back({"max_deviation_db", "Largest deviation", "dB", max_deviation});
        result.metrics.push_back({"max_deviation_hz", "Largest deviation at", "Hz", max_deviation_hz});
        const auto reference_shape = shape(reference_spectrum);
        result.metrics.push_back({"reference_low_cutoff_hz", "Reference low cutoff (-10 dB)", "Hz", reference_shape.low_cutoff});
        result.metrics.push_back({"reference_high_cutoff_hz", "Reference high cutoff (-10 dB)", "Hz", reference_shape.high_cutoff});

        PluginSeries reference_series;
        reference_series.id = "reference_ltas";
        reference_series.label = "Reference long-term spectrum";
        reference_series.x_unit = "Hz";
        reference_series.y_unit = unit;
        reference_series.x = reference_bands.centres;
        reference_series.y = reference_bands.levels;
        result.series.push_back(std::move(reference_series));
        PluginSeries difference_series;
        difference_series.id = "difference";
        difference_series.label = "Evidence minus reference";
        difference_series.x_unit = "Hz";
        difference_series.y_unit = "dB";
        difference_series.x = evidence_bands.centres;
        difference_series.y = difference;
        result.series.push_back(std::move(difference_series));

        table.columns = {"Centre (Hz)", std::string("Evidence (") + unit + ")", std::string("Reference (") + unit + ")", "Difference (dB)"};
        for (std::size_t i = 0; i < count; ++i) {
            table.rows.push_back({format_number(evidence_bands.centres[i], 0), format_number(evidence_bands.levels[i], 1),
                format_number(reference_bands.levels[i], 1), format_number(difference[i], 1)});
        }
        result.tables.push_back(std::move(table));
        result.summary = "The long-term spectra differ by " + format_number(rms, 1) + " dB RMS (correlation " + format_number(correlation, 3)
            + "), at most " + format_number(max_deviation, 1) + " dB near " + format_number(max_deviation_hz, 0) + " Hz.";
        if (reference.audio.sample_rate != rate) {
            result.notes.push_back("The reference was resampled from " + std::to_string(reference.audio.sample_rate) + " Hz to "
                + std::to_string(rate) + " Hz; above " + format_number(reference.audio.sample_rate / 2.0, 0) + " Hz it holds no content.");
        }
        add_notes(result, evidence_shape, normalize, true);
        context.progress(1.0);
        return result;
    }

private:
    static void add_notes(PluginResult& result, const Shape& shape, bool normalize, bool with_reference) {
        if (!shape.low_found) result.notes.push_back("The spectrum does not fall 10 dB below its plateau at low frequencies; the low cutoff is the lowest analysed band.");
        if (!shape.high_found) result.notes.push_back("The spectrum does not fall 10 dB below its plateau before the Nyquist frequency.");
        result.notes.push_back(normalize ? "Levels are aligned on the 1 to 4 kHz range (0 dB)."
                                         : "Levels are power spectral densities per FFT bin, relative to full scale, without alignment.");
        result.notes.push_back("The long-term spectrum mixes the source, the room, the microphone and every processing step; speech and "
            "programme content change it, so recordings are comparable only over long and similar material.");
        if (with_reference) {
            result.notes.push_back("A close match supports, but does not prove, a common device or channel; a difference can come from "
                "the content as well as from the equipment. Levels are clamped 120 dB below the highest band.");
        }
    }

    static PluginDescriptor make_descriptor() {
        PluginDescriptor descriptor;
        descriptor.id = "cy.ltas";
        descriptor.version = "1.0.0";
        descriptor.kind = PluginKind::analyzer;
        descriptor.label = "Long-term spectrum";
        descriptor.category = "Acoustics";
        descriptor.summary = "Measures the long-term average spectrum and compares it with a reference recording.";
        descriptor.scope = PluginScope::selection;
        descriptor.reference = PluginReferenceKind::recording;
        descriptor.reference_label = "a reference recording from the presumed device";
        descriptor.parameters = {
            choice("resolution", "Resolution",
                {{"third_octave", "Third octave"}, {"sixth_octave", "Sixth octave"}, {"fine", "Fine (1/24 octave)"}}, "sixth_octave",
                "Width of the frequency bands."),
            boolean("normalize", "Align levels", true, "Align both spectra on their 1 to 4 kHz level."),
        };
        return descriptor;
    }
};

} // namespace

std::shared_ptr<const Plugin> make_ltas() {
    return std::make_shared<Ltas>();
}

} // namespace cy::audio::tools
