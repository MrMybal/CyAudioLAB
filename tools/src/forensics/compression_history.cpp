#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <numeric>
#include <string>
#include <vector>

#if defined(_M_X64) || defined(_M_AMD64) || defined(__SSE2__)
#include <emmintrin.h>
#define CYAL_COMPRESSION_SSE2 1
#else
#define CYAL_COMPRESSION_SSE2 0
#endif

namespace cy::audio::tools {
namespace {

// Coefficients of an orthonormal MDCT keep the variance of their input: 16-bit rounding (uniform, 1 LSB wide)
// gives a standard deviation of 1 / (32768 * sqrt(12)). Three of them make the absolute near-zero floor.
constexpr double rounding_floor = 3.0 / (32768.0 * 3.4641016151377544);
constexpr double near_zero_relative = 0.02; // Of the sub-band RMS of the granule.
constexpr std::size_t subband_bins = 16;
constexpr double detection_score = 8.0;
constexpr double detection_ratio = 1.5;
constexpr std::size_t mp3_granule = 576;
constexpr std::size_t aac_frame = 1024;

std::span<const float> mono_samples(const AudioView& audio, std::vector<float>& storage) {
    if (audio.channels <= 1) return audio.interleaved;
    storage = mono(audio);
    return storage;
}

float dot(const float* a, const float* b, std::size_t count) {
    std::size_t i = 0;
    float total = 0;
#if CYAL_COMPRESSION_SSE2
    __m128 s0 = _mm_setzero_ps();
    __m128 s1 = _mm_setzero_ps();
    __m128 s2 = _mm_setzero_ps();
    __m128 s3 = _mm_setzero_ps();
    for (; i + 16 <= count; i += 16) {
        s0 = _mm_add_ps(s0, _mm_mul_ps(_mm_loadu_ps(a + i), _mm_loadu_ps(b + i)));
        s1 = _mm_add_ps(s1, _mm_mul_ps(_mm_loadu_ps(a + i + 4), _mm_loadu_ps(b + i + 4)));
        s2 = _mm_add_ps(s2, _mm_mul_ps(_mm_loadu_ps(a + i + 8), _mm_loadu_ps(b + i + 8)));
        s3 = _mm_add_ps(s3, _mm_mul_ps(_mm_loadu_ps(a + i + 12), _mm_loadu_ps(b + i + 12)));
    }
    alignas(16) float lanes[4];
    _mm_store_ps(lanes, _mm_add_ps(_mm_add_ps(s0, s1), _mm_add_ps(s2, s3)));
    total = (lanes[0] + lanes[1]) + (lanes[2] + lanes[3]);
#endif
    float tail[4]{};
    for (; i + 4 <= count; i += 4) {
        for (std::size_t lane = 0; lane < 4; ++lane) tail[lane] += a[i + lane] * b[i + lane];
    }
    total += (tail[0] + tail[1]) + (tail[2] + tail[3]);
    for (; i < count; ++i) total += a[i] * b[i];
    return total;
}

double level_db(double power) {
    return 10 * std::log10(std::max(power, 1e-30));
}

// Long-term power spectrum (Welch, Hann, 50 % overlap).
struct Spectrum {
    std::vector<double> power;
    std::size_t fft{};
    int rate{};
    [[nodiscard]] double bin_hz() const { return static_cast<double>(rate) / static_cast<double>(fft); }
};

Spectrum welch(std::span<const float> x, int rate, std::size_t max_fft, PluginContext& context, double p0, double p1) {
    Spectrum result;
    result.rate = rate;
    std::size_t fft = max_fft;
    while (fft > x.size() && fft > 256) fft /= 2;
    if (x.size() < fft) fail(ErrorCode::invalid_argument, "The selection is too short for a spectrum");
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
    for (std::size_t index = 0; index < count; ++index) {
        if (index % 64 == 0) {
            context.check();
            context.progress(p0 + (p1 - p0) * static_cast<double>(index) / static_cast<double>(count));
        }
        const auto* first = x.data() + index * hop;
        for (std::size_t i = 0; i < fft; ++i) frame[i] = first[i] * window[i];
        transform.forward(frame, bins);
        for (std::size_t bin = 0; bin < bins.size(); ++bin) result.power[bin] += std::norm(bins[bin]);
    }
    for (auto& value : result.power) value /= energy * static_cast<double>(count);
    return result;
}

class BandMeans {
public:
    BandMeans(const std::vector<double>& power, double bin_hz) : prefix_(power.size() + 1, 0.0), bin_hz_(bin_hz) {
        for (std::size_t i = 0; i < power.size(); ++i) prefix_[i + 1] = prefix_[i] + power[i];
    }
    [[nodiscard]] double mean(double low_hz, double high_hz) const {
        const auto last = prefix_.size() - 2;
        auto first = static_cast<std::size_t>(std::clamp(std::ceil(std::max(low_hz, 0.0) / bin_hz_), 0.0, static_cast<double>(last)));
        auto end = static_cast<std::size_t>(std::clamp(std::floor(std::max(high_hz, 0.0) / bin_hz_), 0.0, static_cast<double>(last)));
        if (end < first) end = first;
        return (prefix_[end + 1] - prefix_[first]) / static_cast<double>(end - first + 1);
    }

private:
    std::vector<double> prefix_;
    double bin_hz_;
};

struct Cutoff {
    bool found{};
    double hz{};
    double drop_db{};
};

// Highest frequency before a steep, lasting drop: the band below must exceed the band above, and the whole
// remaining spectrum, by at least threshold_db.
Cutoff find_cutoff(const Spectrum& spectrum, double threshold_db) {
    const auto bin_hz = spectrum.bin_hz();
    const auto nyquist = spectrum.rate / 2.0;
    const BandMeans bands(spectrum.power, bin_hz);
    double peak = 0;
    for (double hz = 100; hz + 250 <= nyquist; hz += 50) peak = std::max(peak, bands.mean(hz - 250, hz + 250));
    Cutoff result{false, nyquist, 0};
    if (peak <= 0) return result;
    struct Point {
        double hz;
        double drop;
        bool ok;
    };
    std::vector<Point> points;
    double best_any = 0;
    for (int step = 0;; ++step) {
        const auto hz = 1000.0 + 10.0 * step;
        if (hz > nyquist - 200) break;
        const auto lower = bands.mean(hz - 600, hz - 100);
        if (lower < peak * 1e-8) {
            points.push_back({hz, 0, false});
            continue;
        }
        const auto upper = bands.mean(hz + 100, std::min(hz + 600, nyquist));
        const auto tail = bands.mean(hz + 100, nyquist);
        const auto drop = std::min(150.0, level_db(lower) - level_db(upper));
        const auto tail_drop = level_db(lower) - level_db(tail);
        best_any = std::max(best_any, drop);
        points.push_back({hz, drop, drop >= threshold_db && tail_drop >= threshold_db});
    }
    result.drop_db = best_any;
    auto last = points.size();
    while (last > 0 && !points[last - 1].ok) --last;
    if (last == 0) return result;
    auto first = last - 1;
    while (first > 0 && points[first - 1].ok) --first;
    auto best = first;
    for (auto i = first; i < last; ++i) {
        if (points[i].drop > points[best].drop) best = i;
    }
    const auto centre = points[best].hz;
    const auto reference = level_db(bands.mean(centre - 600, centre - 100));
    const auto target = reference - std::min(6.0, points[best].drop / 2);
    double edge = centre - 600;
    const auto bin_first = static_cast<long long>(std::ceil((centre - 600) / bin_hz));
    const auto bin_last = static_cast<long long>(std::floor((centre + 600) / bin_hz));
    for (auto bin = bin_first; bin <= bin_last; ++bin) {
        const auto hz = static_cast<double>(bin) * bin_hz;
        if (level_db(bands.mean(hz - 25, hz + 25)) >= target) edge = hz;
    }
    return {true, edge, points[best].drop};
}

// Frame-grid search: MDCT coefficients of a lossy encoder that were quantised to zero come back close to zero
// only when the analysis frames sit on the encoder's grid.
struct Grid {
    bool measured{};
    std::size_t hop{};
    std::size_t granules{};
    std::size_t bins{};
    double low_hz{};
    double high_hz{};
    std::vector<double> scores; // Robust z-score per local offset.
    std::size_t best{};
    double score{};
    double ratio{};
    double near_zero_pct{};
    double median_pct{};
    bool detected{};
    std::string window;
};

std::vector<float> sine_window(std::size_t n) {
    std::vector<float> window(2 * n);
    for (std::size_t i = 0; i < 2 * n; ++i) {
        window[i] = static_cast<float>(std::sin(std::numbers::pi * (static_cast<double>(i) + 0.5) / (2.0 * static_cast<double>(n))));
    }
    return window;
}

double bessel_i0(double x) {
    double sum = 1;
    double term = 1;
    for (int k = 1; k < 60; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < 1e-17 * sum) break;
    }
    return sum;
}

// Kaiser-Bessel-derived window of length 2n (AAC long blocks use alpha = 4).
std::vector<float> kbd_window(std::size_t n, double alpha) {
    std::vector<double> kaiser(n + 1);
    for (std::size_t i = 0; i <= n; ++i) {
        const auto r = 2.0 * static_cast<double>(i) / static_cast<double>(n) - 1.0;
        kaiser[i] = bessel_i0(std::numbers::pi * alpha * std::sqrt(std::max(0.0, 1.0 - r * r)));
    }
    double total = 0;
    for (const auto value : kaiser) total += value;
    std::vector<float> window(2 * n);
    double cumulative = 0;
    for (std::size_t i = 0; i < n; ++i) {
        cumulative += kaiser[i];
        window[i] = static_cast<float>(std::sqrt(cumulative / total));
        window[2 * n - 1 - i] = window[i];
    }
    return window;
}

Grid scan_grid(std::span<const float> x, int rate, std::size_t hop, double kbd_alpha, std::size_t target_granules, double low_hz,
    double high_hz, PluginContext& context, double p0, double p1) {
    Grid grid;
    grid.hop = hop;
    const auto n = hop;
    const auto half = n / 2;
    const auto bin_hz = rate / (2.0 * static_cast<double>(n));
    const auto k0 = static_cast<long long>(std::clamp(std::ceil(low_hz / bin_hz - 0.5), 0.0, static_cast<double>(n - 1)));
    const auto k1 = static_cast<long long>(std::clamp(std::floor(high_hz / bin_hz - 0.5), 0.0, static_cast<double>(n - 1)));
    if (k1 - k0 + 1 < 32 || x.size() < 3 * n) return grid;
    const auto bins = static_cast<std::size_t>(k1 - k0 + 1);
    grid.bins = bins;
    grid.low_hz = (static_cast<double>(k0) + 0.5) * bin_hz;
    grid.high_hz = (static_cast<double>(k1) + 0.5) * bin_hz;
    const auto positions = (x.size() - 3 * n) / n + 1;

    const auto window = kbd_alpha > 0 ? kbd_window(n, kbd_alpha) : sine_window(n);
    // cos(pi / n * (p + 1/2) * (k + 1/2)) = cos(pi * (2p + 1)(2k + 1) / (4n)), reduced exactly modulo 8n.
    const auto scale = static_cast<float>(std::sqrt(2.0 / static_cast<double>(n)));
    std::vector<float> cosines(bins * n);
    for (std::size_t b = 0; b < bins; ++b) {
        const auto k = static_cast<std::uint64_t>(k0) + b;
        for (std::size_t p = 0; p < n; ++p) {
            const auto index = ((2 * static_cast<std::uint64_t>(p) + 1) * (2 * k + 1)) % (8 * static_cast<std::uint64_t>(n));
            cosines[b * n + p] = scale * static_cast<float>(std::cos(std::numbers::pi * static_cast<double>(index) / (4.0 * static_cast<double>(n))));
        }
    }
    std::vector<float> folded(n);
    std::vector<float> coefficients(bins);
    const auto transform = [&](std::size_t start) {
        const float* z = x.data() + start;
        for (std::size_t p = 0; p < half; ++p) {
            folded[p] = -window[3 * half - 1 - p] * z[3 * half - 1 - p] - window[3 * half + p] * z[3 * half + p];
        }
        for (std::size_t p = half; p < n; ++p) {
            folded[p] = window[p - half] * z[p - half] - window[3 * half - 1 - p] * z[3 * half - 1 - p];
        }
        for (std::size_t b = 0; b < bins; ++b) coefficients[b] = dot(cosines.data() + b * n, folded.data(), n);
    };

    // Candidate granules spread over the audio; silent ones (relative to rounding noise) are skipped.
    const auto subbands = (bins + subband_bins - 1) / subband_bins;
    const auto candidates = std::min(positions, 8 * target_granules);
    struct Granule {
        std::size_t base;
        std::vector<float> thresholds;
    };
    std::vector<Granule> accepted;
    for (std::size_t i = 0; i < candidates; ++i) {
        if (i % 32 == 0) context.check();
        const auto m = ((2 * i + 1) * positions) / (2 * candidates);
        transform(m * n);
        double total = 0;
        Granule granule{m * n, std::vector<float>(subbands)};
        for (std::size_t s = 0; s < subbands; ++s) {
            double sum = 0;
            const auto end = std::min(bins, (s + 1) * subband_bins);
            for (auto b = s * subband_bins; b < end; ++b) sum += static_cast<double>(coefficients[b]) * coefficients[b];
            total += sum;
            const auto rms = std::sqrt(sum / static_cast<double>(end - s * subband_bins));
            granule.thresholds[s] = static_cast<float>(std::max(near_zero_relative * rms, rounding_floor));
        }
        if (std::sqrt(total / static_cast<double>(bins)) > 10 * rounding_floor) accepted.push_back(std::move(granule));
    }
    const auto count = std::min(target_granules, accepted.size());
    if (count < 4) return grid;
    std::vector<const Granule*> selected;
    for (std::size_t j = 0; j < count; ++j) selected.push_back(&accepted[(j * accepted.size()) / count]);
    grid.granules = count;

    std::vector<double> counts(n, 0.0);
    for (std::size_t offset = 0; offset < n; ++offset) {
        if (offset % 8 == 0) {
            context.check();
            context.progress(p0 + (p1 - p0) * static_cast<double>(offset) / static_cast<double>(n));
        }
        std::uint64_t near_zero = 0;
        for (const auto* granule : selected) {
            transform(granule->base + offset);
            for (std::size_t b = 0; b < bins; ++b) {
                if (std::abs(coefficients[b]) < granule->thresholds[b / subband_bins]) ++near_zero;
            }
        }
        counts[offset] = static_cast<double>(near_zero);
    }
    const auto centre = median(counts);
    std::vector<double> deviations(n);
    for (std::size_t i = 0; i < n; ++i) deviations[i] = std::abs(counts[i] - centre);
    const auto sigma = std::max(1.4826 * median(deviations), std::sqrt(std::max(centre, 1.0)));
    grid.scores.resize(n);
    for (std::size_t i = 0; i < n; ++i) grid.scores[i] = (counts[i] - centre) / sigma;
    grid.best = static_cast<std::size_t>(std::max_element(grid.scores.begin(), grid.scores.end()) - grid.scores.begin());
    grid.score = grid.scores[grid.best];
    double second = -1e300;
    for (std::size_t i = 0; i < n; ++i) {
        const auto distance = i > grid.best ? i - grid.best : grid.best - i;
        if (std::min(distance, n - distance) <= 2) continue;
        second = std::max(second, grid.scores[i]);
    }
    grid.ratio = grid.score / std::max(second, 1.0);
    const auto total = static_cast<double>(count * bins);
    grid.near_zero_pct = 100.0 * counts[grid.best] / total;
    grid.median_pct = 100.0 * centre / total;
    grid.detected = grid.score > detection_score && grid.ratio > detection_ratio;
    grid.window = kbd_alpha > 0 ? "Kaiser-Bessel-derived" : "sine";
    grid.measured = true;
    return grid;
}

struct EncoderLimit {
    const char* codec;
    double low_hz;
    double high_hz;
};

constexpr EncoderLimit encoder_limits[] = {
    {"Narrowband telephone codecs (G.711, GSM, AMR-NB)", 3200, 4000},
    {"Wideband speech codecs (G.722, AMR-WB, Opus wideband)", 6800, 8000},
    {"Super-wideband speech codecs (EVS, Opus super-wideband)", 11500, 16000},
    {"MP3 64 kbit/s", 11000, 14500},
    {"MP3 96 kbit/s", 14500, 15500},
    {"MP3 128 kbit/s", 15500, 17000},
    {"MP3 160 kbit/s", 17000, 18000},
    {"MP3 192 kbit/s", 18500, 20000},
    {"MP3 256 to 320 kbit/s", 19500, 20500},
    {"AAC-LC 64 to 96 kbit/s", 12000, 15500},
    {"AAC-LC 128 kbit/s", 15500, 17500},
    {"AAC-LC 192 to 256 kbit/s", 18000, 20000},
    {"Resampled from 16 kHz", 7500, 8000},
    {"Resampled from 22.05 kHz", 10500, 11025},
    {"Resampled from 32 kHz", 15000, 16000},
};

std::string khz(double hz) {
    return format_number(hz / 1000, 1) + " kHz";
}

class CompressionHistory final : public BasicPlugin {
public:
    CompressionHistory() : BasicPlugin(make_descriptor()) {}

    [[nodiscard]] PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        if (rate <= 0) fail(ErrorCode::invalid_argument, "The input has no sample rate");
        std::vector<float> storage;
        const auto x = mono_samples(request.input.audio, storage);
        if (x.size() < 4096) fail(ErrorCode::invalid_argument, "The selection is too short: compression history needs at least 4096 samples");
        const auto& parameters = request.parameters;
        const bool mp3 = parameters.flag("mp3_grid");
        const bool aac = parameters.flag("aac_grid");
        const auto max_seconds = parameters.number("max_seconds");
        const auto threshold = parameters.number("cutoff_drop_db");
        const auto nyquist = rate / 2.0;

        const auto spectrum = welch(x, rate, 8192, context, 0.0, 0.1);
        const auto cutoff = find_cutoff(spectrum, threshold);
        const auto bandwidth = cutoff.found ? cutoff.hz : nyquist;
        const auto analysed = x.first(std::min<std::size_t>(x.size(), frames_for(max_seconds, rate)));
        const auto high_hz = std::min({16000.0, 0.9 * bandwidth, 0.45 * rate});
        const auto low_hz = std::min(2000.0, 0.3 * bandwidth);
        const auto grid_end = aac && mp3 ? 0.4 : 1.0;
        Grid mp3_result;
        Grid aac_result;
        if (mp3) mp3_result = scan_grid(analysed, rate, mp3_granule, 0.0, 48, low_hz, high_hz, context, 0.1, grid_end);
        if (aac) {
            // AAC long blocks use a sine or a Kaiser-Bessel-derived window: both are searched, the stronger grid is kept.
            const auto aac_start = mp3 ? grid_end : 0.1;
            const auto aac_middle = (aac_start + 1.0) / 2;
            aac_result = scan_grid(analysed, rate, aac_frame, 0.0, 20, low_hz, high_hz, context, aac_start, aac_middle);
            auto kbd = scan_grid(analysed, rate, aac_frame, 4.0, 20, low_hz, high_hz, context, aac_middle, 1.0);
            if (kbd.measured && (!aac_result.measured || kbd.score > aac_result.score)) aac_result = std::move(kbd);
        }
        context.progress(1.0);

        PluginResult result;
        result.metrics.push_back({"bandwidth_hz", "Bandwidth", "Hz", bandwidth});
        result.metrics.push_back({"cutoff_drop_db", cutoff.found ? "Cutoff drop" : "Steepest drop", "dB", cutoff.drop_db});
        const auto phase_of = [&](const Grid& grid) {
            return static_cast<double>((request.input.first_frame + grid.best) % grid.hop);
        };
        const auto add_grid = [&](const Grid& grid, const std::string& prefix, const std::string& name) {
            if (!grid.measured) {
                result.notes.push_back("The " + name + " frame grid could not be measured: the analysed audio is too short, too quiet or "
                    "too narrow in bandwidth.");
                return;
            }
            result.metrics.push_back({prefix + "_grid_offset", name + " grid phase", "samples", phase_of(grid)});
            result.metrics.push_back({prefix + "_grid_score", name + " grid score", "", grid.score});
            result.metrics.push_back({prefix + "_grid_ratio", name + " grid peak ratio", "", grid.ratio});
            result.metrics.push_back({prefix + "_grid_near_zero_pct", name + " near-zero coefficients", "%", grid.near_zero_pct});
            result.metrics.push_back({prefix + "_grid_detected", name + " grid detected", "", grid.detected ? 1.0 : 0.0});
            PluginSeries series;
            series.id = prefix + "_grid_score";
            series.label = name + " grid score by phase";
            series.x_unit = "samples";
            series.y_unit = "z";
            series.display = SeriesDisplay::bars;
            series.x.resize(grid.hop);
            series.y.resize(grid.hop);
            const auto shift = request.input.first_frame % grid.hop;
            for (std::size_t phase = 0; phase < grid.hop; ++phase) {
                const auto local = (phase + grid.hop - shift) % grid.hop;
                series.x[phase] = static_cast<double>(phase);
                series.y[phase] = grid.scores[local];
            }
            result.series.push_back(std::move(series));
            result.notes.push_back(name + " grid: " + std::to_string(grid.granules) + " frames of " + std::to_string(grid.hop)
                + " samples, " + std::to_string(grid.bins) + " coefficients from " + khz(grid.low_hz) + " to " + khz(grid.high_hz)
                + ", " + grid.window + " window; best phase " + format_number(phase_of(grid), 0) + " with " + format_number(grid.near_zero_pct, 1)
                + " % near-zero coefficients against a median of " + format_number(grid.median_pct, 1) + " %.");
        };

        PluginSeries spectrum_series;
        spectrum_series.id = "long_term_spectrum";
        spectrum_series.label = "Long-term spectrum";
        spectrum_series.x_unit = "Hz";
        spectrum_series.y_unit = "dB";
        const auto pool = (spectrum.power.size() + 3999) / 4000;
        for (std::size_t first = 0; first < spectrum.power.size(); first += pool) {
            const auto end = std::min(spectrum.power.size(), first + pool);
            double sum = 0;
            for (auto i = first; i < end; ++i) sum += spectrum.power[i];
            spectrum_series.x.push_back(spectrum.bin_hz() * (static_cast<double>(first + end - 1) / 2.0));
            spectrum_series.y.push_back(power_db(sum / static_cast<double>(end - first), -200));
        }
        result.series.push_back(std::move(spectrum_series));
        if (mp3) add_grid(mp3_result, "mp3", "MP3");
        if (aac) add_grid(aac_result, "aac", "AAC");

        PluginTable table;
        table.id = "encoder_limits";
        table.label = "Typical encoder upper limits (indicative)";
        table.columns = {"Codec or origin", "Typical upper limit", "Consistent with measured bandwidth"};
        for (const auto& limit : encoder_limits) {
            if (limit.low_hz >= nyquist) continue;
            const bool consistent = cutoff.found && bandwidth >= limit.low_hz - 250 && bandwidth <= limit.high_hz + 250;
            table.rows.push_back({limit.codec, khz(limit.low_hz) + " to " + khz(limit.high_hz), consistent ? "yes" : ""});
        }
        result.tables.push_back(std::move(table));

        const bool mp3_found = mp3_result.measured && mp3_result.detected;
        const bool aac_found = aac_result.measured && aac_result.detected;
        const auto band_text = cutoff.found ? "the spectrum ends with a steep cutoff at " + khz(bandwidth)
                                            : std::string("the spectrum shows no steep cutoff below the Nyquist frequency");
        if (mp3_found || aac_found) {
            std::string codecs;
            if (mp3_found) codecs = "MP3 (grid phase " + format_number(phase_of(mp3_result), 0) + ", score " + format_number(mp3_result.score, 1) + ")";
            if (aac_found) {
                if (!codecs.empty()) codecs += " and ";
                codecs += "AAC (grid phase " + format_number(phase_of(aac_result), 0) + ", score " + format_number(aac_result.score, 1) + ")";
            }
            result.summary = "Traces of a previous " + codecs + " encoding were found and " + band_text + ".";
        } else if ((mp3 && mp3_result.measured) || (aac && aac_result.measured)) {
            result.summary = "No frame-grid trace of a previous lossy encoding was found and " + band_text + ".";
        } else {
            result.summary = "No frame grid was measured and " + band_text + ".";
        }
        if (cutoff.found && cutoff.drop_db >= 150) {
            result.notes.push_back("Above the cutoff the spectrum is empty (digital zero); the drop is reported as 150 dB.");
        }
        result.notes.push_back("A negative result does not prove the absence of compression: high bitrates, resampling, added noise, "
            "level changes, later processing or a different codec can hide the traces.");
        result.notes.push_back("The frame grid is searched with a plain MDCT (576 coefficients with a sine window for MP3, 1024 with sine and "
            "Kaiser-Bessel-derived windows for AAC) that approximates the encoders' filter banks; short blocks, very high bitrates and "
            "other codecs weaken or hide the trace.");
        result.notes.push_back("The grid phase is the track frame modulo the frame length; encoder and decoder delays shift the grid, so it "
            "does not give the frame boundaries of the original file.");
        result.notes.push_back("A steep cutoff is consistent with the low-pass of a lossy encoder but also with resampling or a deliberate "
            "filter; the table of typical encoder limits is indicative only.");
        return result;
    }

private:
    static PluginDescriptor make_descriptor() {
        PluginDescriptor descriptor;
        descriptor.id = "cy.compression_history";
        descriptor.version = "1.0.0";
        descriptor.kind = PluginKind::analyzer;
        descriptor.label = "Compression history";
        descriptor.category = "Authenticity";
        descriptor.summary = "Looks for traces of a previous lossy encoding (frame grid and bandwidth) in decoded audio.";
        descriptor.scope = PluginScope::selection;
        descriptor.parameters = {
            boolean("mp3_grid", "MP3 grid", true, "Search the 576-sample MDCT frame grid of MP3."),
            boolean("aac_grid", "AAC grid", false, "Search the 1024-sample MDCT frame grid of AAC (slower)."),
            number("max_seconds", "Analysed duration", "s", 5, 120, 30, "Audio used for the frame-grid search, from the start of the selection."),
            number("cutoff_drop_db", "Cutoff drop", "dB", 10, 60, 25, "Minimum drop of the spectrum above the bandwidth limit."),
        };
        return descriptor;
    }
};

} // namespace

std::shared_ptr<const Plugin> make_compression_history() {
    return std::make_shared<CompressionHistory>();
}

} // namespace cy::audio::tools
