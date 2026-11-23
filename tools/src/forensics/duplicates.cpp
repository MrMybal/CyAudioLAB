#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

namespace cy::audio::tools {
namespace {

constexpr std::size_t temporal_half_window = 25; // Frames on each side for a bin's temporal neighbourhood.
constexpr int peak_time_radius = 2;
constexpr int peak_bin_radius = 2;
constexpr double peak_salience_db = 6.0;
constexpr double peak_floor_db = -100.0;
constexpr std::size_t peaks_per_frame = 3;
constexpr std::uint32_t target_frames = 40;
constexpr int target_bins = 63;
constexpr std::size_t fan_out = 4;
constexpr std::size_t max_hash_count = 12;
constexpr std::size_t min_cluster_pairs = 5;
constexpr std::uint32_t cluster_gap_frames = 200;
constexpr std::size_t max_candidates = 200;
constexpr std::size_t chunk_frames = 4000;
constexpr std::size_t max_events = 500;
constexpr std::size_t gap_blocks = 3;

std::span<const float> mono_samples(const AudioView& audio, std::vector<float>& storage) {
    if (audio.channels <= 1) return audio.interleaved;
    storage = mono(audio);
    return storage;
}

// Second-order section (RBJ), direct form I in double precision.
struct Biquad {
    double b0{}, b1{}, b2{}, a1{}, a2{};
    double x1{}, x2{}, y1{}, y2{};
    double process(double x) {
        const auto y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        return y;
    }
};

Biquad design(bool high_pass, double hz, double q, int rate) {
    const auto w = 2 * std::numbers::pi * hz / rate;
    const auto alpha = std::sin(w) / (2 * q);
    const auto c = std::cos(w);
    const auto a0 = 1 + alpha;
    Biquad filter;
    if (high_pass) {
        filter.b0 = (1 + c) / 2 / a0;
        filter.b1 = -(1 + c) / a0;
    } else {
        filter.b0 = (1 - c) / 2 / a0;
        filter.b1 = (1 - c) / a0;
    }
    filter.b2 = filter.b0;
    filter.a1 = -2 * c / a0;
    filter.a2 = (1 - alpha) / a0;
    return filter;
}

// Fourth-order Butterworth band-pass applied on demand to a range of the input, after a pre-roll.
class BandSignal {
public:
    BandSignal(std::span<const float> x, int rate, double low_hz, double high_hz)
        : x_(x), rate_(rate), low_(low_hz), high_(high_hz), preroll_(static_cast<std::size_t>(frames_for(0.1, rate))) {}

    [[nodiscard]] std::vector<float> range(std::size_t begin, std::size_t end) const {
        end = std::min(end, x_.size());
        std::vector<float> result(end > begin ? end - begin : 0);
        if (result.empty()) return result;
        Biquad stages[4] = {design(true, low_, 0.5411961, rate_), design(true, low_, 1.3065630, rate_),
            design(false, high_, 0.5411961, rate_), design(false, high_, 1.3065630, rate_)};
        const auto start = begin > preroll_ ? begin - preroll_ : 0;
        for (auto i = start; i < end; ++i) {
            double value = x_[i];
            for (auto& stage : stages) value = stage.process(value);
            if (i >= begin) result[i - begin] = static_cast<float>(value);
        }
        return result;
    }

private:
    std::span<const float> x_;
    int rate_;
    double low_;
    double high_;
    std::size_t preroll_;
};

struct Peak {
    std::uint32_t frame;
    std::uint32_t bin; // Relative to the first bin of the band.
};

struct Entry {
    std::uint32_t hash;
    std::uint32_t frame;
};

struct Pair {
    std::int32_t offset; // Frames.
    std::uint32_t frame; // Earlier occurrence.
};

struct Candidate {
    std::int64_t offset;
    std::uint32_t first;
    std::uint32_t last;
    std::size_t pairs;
};

struct Repeat {
    std::size_t begin;  // Earlier passage, relative samples.
    std::size_t end;
    std::size_t offset; // Later passage = earlier + offset.
    double similarity;
};

class Duplicates final : public BasicPlugin {
public:
    Duplicates() : BasicPlugin(make_descriptor()) {}

    [[nodiscard]] PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        const auto rate = request.input.audio.sample_rate;
        if (rate <= 0) fail(ErrorCode::invalid_argument, "The input has no sample rate");
        std::vector<float> storage;
        const auto x = mono_samples(request.input.audio, storage);
        const auto& parameters = request.parameters;
        const auto min_duration = parameters.number("min_duration_s");
        const auto min_gap = parameters.number("min_gap_s");
        const auto min_similarity = parameters.number("min_similarity");
        const auto band_low = parameters.number("band_low_hz");
        const auto band_high = std::min(parameters.number("band_high_hz"), 0.48 * rate);
        if (band_high <= band_low * 1.5) {
            fail(ErrorCode::invalid_argument, "The analysed band is too narrow: the upper limit must exceed 1.5 times the lower limit and stay below the Nyquist frequency");
        }

        // STFT of about 32 ms, hop 10 ms.
        const auto nominal = 0.032 * rate;
        auto fft_size = next_power_of_two(static_cast<std::size_t>(std::ceil(nominal)));
        if (static_cast<double>(fft_size) > nominal * std::numbers::sqrt2 && fft_size > 64) fft_size /= 2;
        const auto hop = static_cast<std::size_t>(frames_for(0.01, rate));
        const auto bin_hz = static_cast<double>(rate) / static_cast<double>(fft_size);
        const auto first_bin = static_cast<std::size_t>(std::ceil(band_low / bin_hz));
        const auto last_bin = std::min(static_cast<std::size_t>(std::floor(band_high / bin_hz)), fft_size / 2 - 1);
        const auto band_bins = last_bin >= first_bin ? last_bin - first_bin + 1 : 0;

        PluginResult result;
        const auto min_duration_samples = static_cast<std::size_t>(frames_for(min_duration, rate));
        const auto frames = x.size() >= fft_size ? 1 + (x.size() - fft_size) / hop : 0;
        if (band_bins < 8 || frames < 2 * temporal_half_window || x.size() < 2 * min_duration_samples) {
            result.summary = "The selection is too short to search for repeated passages.";
            result.metrics.push_back({"repeat_count", "Repeated passages", "", 0});
            result.notes.push_back("At least twice the minimum duration, and half a second, are needed.");
            return result;
        }

        // 1. Spectral peaks that stand out from their bin's temporal neighbourhood (steady tones do not).
        const auto peaks = find_peaks(x, fft_size, hop, first_bin, band_bins, frames, context);
        context.progress(0.4);

        // 2. Landmark hashes (f1, f2 - f1, dt).
        std::vector<Entry> entries;
        for (std::size_t i = 0; i < peaks.size(); ++i) {
            std::size_t paired = 0;
            for (auto j = i + 1; j < peaks.size() && paired < fan_out; ++j) {
                const auto dt = peaks[j].frame - peaks[i].frame;
                if (dt > target_frames) break;
                if (dt == 0) continue;
                const auto df = static_cast<int>(peaks[j].bin) - static_cast<int>(peaks[i].bin);
                if (std::abs(df) > target_bins) continue;
                const auto hash = ((peaks[i].bin & 0x1FFU) << 13) | (static_cast<std::uint32_t>(df + 64) << 6) | dt;
                entries.push_back({hash, peaks[i].frame});
                ++paired;
            }
        }
        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
            return a.hash != b.hash ? a.hash < b.hash : a.frame < b.frame;
        });
        context.check();

        // 3. Offsets between equal hashes; hashes that are too common are dropped.
        const auto min_offset = std::max<std::int64_t>(static_cast<std::int64_t>(std::ceil(min_gap * rate / static_cast<double>(hop))),
            static_cast<std::int64_t>(fft_size / hop) + 1);
        std::vector<Pair> pairs;
        for (std::size_t first = 0; first < entries.size();) {
            auto end = first + 1;
            while (end < entries.size() && entries[end].hash == entries[first].hash) ++end;
            if (end - first <= max_hash_count) {
                for (auto i = first; i < end; ++i) {
                    for (auto j = i + 1; j < end; ++j) {
                        const auto offset = static_cast<std::int64_t>(entries[j].frame) - static_cast<std::int64_t>(entries[i].frame);
                        if (offset >= min_offset) pairs.push_back({static_cast<std::int32_t>(offset), entries[i].frame});
                    }
                }
            }
            first = end;
        }
        entries.clear();
        entries.shrink_to_fit();
        std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) {
            return a.offset != b.offset ? a.offset < b.offset : a.frame < b.frame;
        });
        context.check();
        context.progress(0.5);

        // 4. Clusters of consistent offset (within one frame) along time.
        const auto candidates = find_candidates(pairs);
        pairs.clear();
        pairs.shrink_to_fit();

        // 5. Verification by band-limited waveform correlation, with the exact sample offset.
        const BandSignal band(x, rate, band_low, band_high);
        std::vector<Repeat> repeats;
        for (std::size_t index = 0; index < candidates.size(); ++index) {
            context.check();
            context.progress(0.5 + 0.45 * static_cast<double>(index) / static_cast<double>(candidates.size()));
            const auto& candidate = candidates[index];
            const bool known = std::any_of(repeats.begin(), repeats.end(), [&](const Repeat& item) {
                const auto difference = std::abs(static_cast<std::int64_t>(item.offset) - candidate.offset * static_cast<std::int64_t>(hop));
                const auto begin = static_cast<std::size_t>(candidate.first) * hop;
                return difference <= static_cast<std::int64_t>(2 * hop) && begin + hop >= item.begin && begin <= item.end;
            });
            if (known) continue;
            if (auto repeat = verify(x, band, rate, fft_size, hop, candidate, min_similarity, context)) {
                if (repeat->end - repeat->begin >= min_duration_samples && repeat->similarity >= min_similarity) repeats.push_back(*repeat);
            }
        }

        // Duplicates of the same pair (neighbouring offsets, split clusters) are merged.
        std::sort(repeats.begin(), repeats.end(), [](const Repeat& a, const Repeat& b) {
            const auto da = a.end - a.begin;
            const auto db = b.end - b.begin;
            if (da != db) return da > db;
            if (a.similarity != b.similarity) return a.similarity > b.similarity;
            return a.offset != b.offset ? a.offset < b.offset : a.begin < b.begin;
        });
        std::vector<Repeat> kept;
        for (const auto& repeat : repeats) {
            const bool duplicate = std::any_of(kept.begin(), kept.end(), [&](const Repeat& item) {
                const auto difference = repeat.offset > item.offset ? repeat.offset - item.offset : item.offset - repeat.offset;
                return difference <= 2 * hop && repeat.begin < item.end && item.begin < repeat.end;
            });
            if (!duplicate) kept.push_back(repeat);
        }
        const auto total = kept.size();
        if (kept.size() > max_events) {
            std::stable_sort(kept.begin(), kept.end(), [](const Repeat& a, const Repeat& b) { return a.similarity > b.similarity; });
            kept.resize(max_events);
        }
        std::sort(kept.begin(), kept.end(), [](const Repeat& a, const Repeat& b) {
            return a.begin + a.offset != b.begin + b.offset ? a.begin + a.offset < b.begin + b.offset : a.begin < b.begin;
        });

        const auto origin = request.input.first_frame;
        PluginTable table;
        table.id = "repeats";
        table.label = "Repeated passages";
        table.columns = {"Original start", "Original end", "Copy start", "Copy end", "Offset (s)", "Similarity"};
        double repeated = 0;
        for (const auto& repeat : kept) {
            PluginEvent event;
            event.kind = "repeat";
            const auto duration = seconds(repeat.end - repeat.begin, rate);
            repeated += duration;
            event.label = "Repeated passage (" + format_number(duration, 2) + " s, similarity " + format_number(repeat.similarity, 3) + ")";
            event.frames = {origin + repeat.begin + repeat.offset, origin + repeat.end + repeat.offset};
            event.related = FrameRange{origin + repeat.begin, origin + repeat.end};
            event.score = repeat.similarity;
            event.severity = EventSeverity::warning;
            event.detail = "The passage " + format_seconds(event.frames.begin, rate) + " to " + format_seconds(event.frames.end, rate)
                + " repeats " + format_seconds(event.related->begin, rate) + " to " + format_seconds(event.related->end, rate)
                + " (offset " + format_number(seconds(repeat.offset, rate), 3) + " s).";
            table.rows.push_back({format_seconds(event.related->begin, rate), format_seconds(event.related->end, rate),
                format_seconds(event.frames.begin, rate), format_seconds(event.frames.end, rate),
                format_number(seconds(repeat.offset, rate), 3), format_number(repeat.similarity, 3)});
            result.events.push_back(std::move(event));
        }
        result.metrics.push_back({"repeat_count", "Repeated passages", "", static_cast<double>(total)});
        result.metrics.push_back({"repeated_duration_s", "Repeated duration", "s", repeated});
        if (!kept.empty()) {
            double best = 0;
            for (const auto& repeat : kept) best = std::max(best, repeat.similarity);
            result.metrics.push_back({"max_similarity", "Highest similarity", "", best});
        }
        if (!table.rows.empty()) result.tables.push_back(std::move(table));
        result.summary = total == 0 ? "No repeated passage was found within the analysed band."
            : std::to_string(total) + (total == 1 ? " passage is" : " passages are") + " repeated within the recording ("
                + format_number(repeated, 2) + " s in total).";
        if (total > kept.size()) result.notes.push_back("Only the " + std::to_string(max_events) + " most similar repetitions are listed.");
        result.notes.push_back("Similarity is the normalised correlation of the waveforms filtered to " + format_number(band_low, 0) + " to "
            + format_number(band_high, 0) + " Hz; a copy that was re-encoded, resampled, time-stretched, filtered or mixed with other sound "
            "may fall below the threshold or be missed.");
        result.notes.push_back("Genuine repetitions exist: music loops, ring tones, recorded announcements, machine noise or a speaker "
            "repeating a phrase; a repetition is not by itself proof of an edit.");
        result.notes.push_back("Digital silence and steady tones are ignored; passage boundaries are accurate to about 10 ms.");
        context.progress(1.0);
        return result;
    }

private:
    static std::vector<Peak> find_peaks(std::span<const float> x, std::size_t fft_size, std::size_t hop, std::size_t first_bin,
        std::size_t band_bins, std::size_t frames, PluginContext& context) {
        Fft fft(fft_size);
        const auto window = hann(fft_size, false);
        double energy = 0;
        for (const auto value : window) energy += static_cast<double>(value) * value;
        std::vector<float> frame(fft_size);
        std::vector<std::complex<float>> spectrum(fft.bins());
        std::vector<Peak> peaks;
        std::vector<float> rows;
        std::vector<double> prefix;
        struct Local {
            double salience;
            std::uint32_t bin;
        };
        std::vector<Local> local;
        for (std::size_t chunk = 0; chunk < frames; chunk += chunk_frames) {
            context.check();
            context.progress(0.4 * static_cast<double>(chunk) / static_cast<double>(frames));
            const auto chunk_end = std::min(frames, chunk + chunk_frames);
            const auto row_first = chunk > temporal_half_window ? chunk - temporal_half_window : 0;
            const auto row_end = std::min(frames, chunk_end + temporal_half_window);
            const auto row_count = row_end - row_first;
            rows.assign(row_count * band_bins, 0.0F);
            for (std::size_t r = 0; r < row_count; ++r) {
                const auto* samples = x.data() + (row_first + r) * hop;
                for (std::size_t i = 0; i < fft_size; ++i) frame[i] = samples[i] * window[i];
                fft.forward(frame, spectrum);
                for (std::size_t b = 0; b < band_bins; ++b) {
                    rows[r * band_bins + b] = static_cast<float>(power_db(std::norm(spectrum[first_bin + b]) / energy, -200));
                }
            }
            // Prefix sums per bin along time for the temporal mean.
            prefix.assign((row_count + 1) * band_bins, 0.0);
            for (std::size_t r = 0; r < row_count; ++r) {
                for (std::size_t b = 0; b < band_bins; ++b) prefix[(r + 1) * band_bins + b] = prefix[r * band_bins + b] + rows[r * band_bins + b];
            }
            const auto at = [&](std::size_t r, std::size_t b) { return rows[r * band_bins + b]; };
            for (auto t = chunk; t < chunk_end; ++t) {
                const auto r = t - row_first;
                const auto mean_first = (t > temporal_half_window ? t - temporal_half_window : 0) - row_first;
                const auto mean_end = std::min(frames, t + temporal_half_window + 1) - row_first;
                local.clear();
                for (std::size_t b = 0; b < band_bins; ++b) {
                    const auto value = at(r, b);
                    if (value < peak_floor_db) continue;
                    const auto mean = (prefix[mean_end * band_bins + b] - prefix[mean_first * band_bins + b]) / static_cast<double>(mean_end - mean_first);
                    const auto salience = value - mean;
                    if (salience < peak_salience_db) continue;
                    bool maximum = true;
                    for (int dr = -peak_time_radius; dr <= peak_time_radius && maximum; ++dr) {
                        const auto rr = static_cast<std::int64_t>(r) + dr;
                        if (rr < 0 || rr >= static_cast<std::int64_t>(row_count)) continue;
                        for (int db = -peak_bin_radius; db <= peak_bin_radius; ++db) {
                            const auto bb = static_cast<std::int64_t>(b) + db;
                            if ((dr == 0 && db == 0) || bb < 0 || bb >= static_cast<std::int64_t>(band_bins)) continue;
                            const auto other = at(static_cast<std::size_t>(rr), static_cast<std::size_t>(bb));
                            const bool earlier = dr < 0 || (dr == 0 && db < 0);
                            if (earlier ? other >= value : other > value) {
                                maximum = false;
                                break;
                            }
                        }
                    }
                    if (maximum) local.push_back({salience, static_cast<std::uint32_t>(b)});
                }
                std::sort(local.begin(), local.end(), [](const Local& a, const Local& b) {
                    return a.salience != b.salience ? a.salience > b.salience : a.bin < b.bin;
                });
                if (local.size() > peaks_per_frame) local.resize(peaks_per_frame);
                std::sort(local.begin(), local.end(), [](const Local& a, const Local& b) { return a.bin < b.bin; });
                for (const auto& item : local) peaks.push_back({static_cast<std::uint32_t>(t), item.bin});
            }
        }
        return peaks;
    }

    static std::vector<Candidate> find_candidates(const std::vector<Pair>& pairs) {
        // Counts per offset.
        std::vector<std::int32_t> offsets;
        std::vector<std::size_t> starts;
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            if (offsets.empty() || pairs[i].offset != offsets.back()) {
                offsets.push_back(pairs[i].offset);
                starts.push_back(i);
            }
        }
        starts.push_back(pairs.size());
        const auto count_of = [&](std::size_t index) { return starts[index + 1] - starts[index]; };
        // Count over offset +/- 1 frame (neighbouring entries when they exist).
        const auto window_count = [&](std::size_t index, std::size_t& first, std::size_t& last) {
            first = index;
            last = index;
            std::size_t total = count_of(index);
            if (index > 0 && offsets[index - 1] == offsets[index] - 1) {
                first = index - 1;
                total += count_of(index - 1);
            }
            if (index + 1 < offsets.size() && offsets[index + 1] == offsets[index] + 1) {
                last = index + 1;
                total += count_of(index + 1);
            }
            return total;
        };
        std::vector<Candidate> candidates;
        std::vector<std::uint32_t> times;
        for (std::size_t index = 0; index < offsets.size(); ++index) {
            std::size_t first = 0;
            std::size_t last = 0;
            const auto total = window_count(index, first, last);
            if (total < min_cluster_pairs) continue;
            std::size_t a = 0;
            std::size_t b = 0;
            if (first < index && window_count(first, a, b) >= total) continue;
            if (last > index && window_count(last, a, b) > total) continue;
            times.clear();
            for (auto i = starts[first]; i < starts[last + 1]; ++i) times.push_back(pairs[i].frame);
            std::sort(times.begin(), times.end());
            for (std::size_t begin = 0; begin < times.size();) {
                auto end = begin + 1;
                while (end < times.size() && times[end] - times[end - 1] <= cluster_gap_frames) ++end;
                if (end - begin >= min_cluster_pairs) candidates.push_back({offsets[index], times[begin], times[end - 1], end - begin});
                begin = end;
            }
        }
        std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.pairs > b.pairs; });
        if (candidates.size() > max_candidates) candidates.resize(max_candidates);
        return candidates;
    }

    // Block correlations of the band-limited signal between p and p + offset; blocks of 20 ms every 10 ms.
    struct Blocks {
        std::size_t length;
        std::size_t step;
        double threshold;
    };

    static std::vector<char> match_blocks(const BandSignal& band, std::size_t first_block, std::size_t count, std::size_t offset,
        const Blocks& blocks) {
        std::vector<char> result(count, 0);
        if (count == 0) return result;
        const auto begin = first_block;
        const auto end = first_block + (count - 1) * blocks.step + blocks.length;
        const auto a = band.range(begin, end);
        const auto b = band.range(begin + offset, end + offset);
        if (a.size() < end - begin || b.size() < end - begin) return result;
        for (std::size_t i = 0; i < count; ++i) {
            const auto start = i * blocks.step;
            double ab = 0;
            double aa = 0;
            double bb = 0;
            for (std::size_t j = start; j < start + blocks.length; ++j) {
                ab += static_cast<double>(a[j]) * b[j];
                aa += static_cast<double>(a[j]) * a[j];
                bb += static_cast<double>(b[j]) * b[j];
            }
            const auto floor = 1e-10 * static_cast<double>(blocks.length);
            result[i] = aa > floor && bb > floor && ab / std::sqrt(aa * bb) >= blocks.threshold ? 1 : 0;
        }
        return result;
    }

    static std::optional<Repeat> verify(std::span<const float> x, const BandSignal& band, int rate, std::size_t fft_size,
        std::size_t hop, const Candidate& candidate, double min_similarity, PluginContext& context) {
        const auto size = x.size();
        const auto coarse = static_cast<std::size_t>(candidate.offset) * hop;
        auto a0 = static_cast<std::size_t>(candidate.first) * hop;
        auto a1 = std::min(size, static_cast<std::size_t>(candidate.last) * hop + fft_size);
        // Exact offset from at most 5 s around the middle of the cluster.
        const auto span_limit = static_cast<std::size_t>(frames_for(5, rate));
        if (a1 - a0 > span_limit) {
            const auto middle = (a0 + a1) / 2;
            a0 = middle - span_limit / 2;
            a1 = a0 + span_limit;
        }
        const auto margin = 2 * hop;
        if (coarse < margin || a1 + coarse + margin > size) return std::nullopt;
        const auto original = band.range(a0, a1);
        const auto shifted = band.range(a0 + coarse - margin, a1 + coarse + margin);
        const auto alignment = align(original, shifted, 2 * margin, context);
        const auto refined = static_cast<std::int64_t>(coarse) - static_cast<std::int64_t>(margin) + alignment.lag;
        if (alignment.correlation < 0.3 || refined <= 0) return std::nullopt;
        const auto offset = static_cast<std::size_t>(refined);

        const Blocks blocks{static_cast<std::size_t>(frames_for(0.02, rate)), static_cast<std::size_t>(frames_for(0.01, rate)),
            std::max(0.5, min_similarity - 0.1)};
        if (size < offset + blocks.length) return std::nullopt;
        const auto last_start = size - offset - blocks.length; // Last block start with the copy inside the input.
        // Longest matching run inside the cluster, gaps of up to gap_blocks allowed.
        const auto cluster_last = std::min(a1 > blocks.length ? a1 - blocks.length : 0, last_start);
        if (cluster_last < a0) return std::nullopt;
        const auto cluster_count = (cluster_last - a0) / blocks.step + 1;
        const auto flags = match_blocks(band, a0, cluster_count, offset, blocks);
        std::size_t best_first = 0;
        std::size_t best_last = 0;
        std::size_t best_matches = 0;
        for (std::size_t i = 0; i < cluster_count;) {
            if (!flags[i]) {
                ++i;
                continue;
            }
            auto last = i;
            std::size_t matches = 0;
            std::size_t misses = 0;
            auto j = i;
            for (; j < cluster_count; ++j) {
                if (flags[j]) {
                    last = j;
                    ++matches;
                    misses = 0;
                } else if (++misses > gap_blocks) {
                    break;
                }
            }
            if (matches > best_matches) {
                best_matches = matches;
                best_first = i;
                best_last = last;
            }
            i = last + 1;
        }
        if (best_matches == 0) return std::nullopt;
        auto begin = a0 + best_first * blocks.step;
        auto last_block = a0 + best_last * blocks.step;

        // Extension block by block in both directions, through gaps of up to gap_blocks; the earlier passage must
        // end before the copy starts. Block flags are computed in batches.
        constexpr std::size_t batch = 200;
        std::vector<char> cache;
        std::size_t cache_first = 0;
        const auto flag = [&](std::size_t position, bool backwards, std::size_t limit) {
            const auto step = blocks.step;
            if (cache.empty() || position < cache_first || position >= cache_first + cache.size() * step
                || (position - cache_first) % step != 0) {
                std::size_t first = position;
                std::size_t count = 1;
                if (backwards) {
                    const auto back = std::min(batch - 1, position / step);
                    first = position - back * step;
                    count = back + 1;
                } else {
                    count = std::min(batch, (limit - position) / step + 1);
                }
                context.check();
                cache = match_blocks(band, first, count, offset, blocks);
                cache_first = first;
            }
            return cache[(position - cache_first) / blocks.step] != 0;
        };
        const auto copy_floor = last_block + blocks.length; // The copy may not start before the earlier passage ends.
        for (std::size_t cursor = begin, misses = 0; cursor >= blocks.step && misses <= gap_blocks;) {
            cursor -= blocks.step;
            if (cursor + offset < copy_floor) break;
            if (flag(cursor, true, 0)) {
                begin = cursor;
                misses = 0;
            } else {
                ++misses;
            }
        }
        cache.clear();
        const auto limit = std::min(last_start, begin + offset > blocks.length ? begin + offset - blocks.length : 0);
        if (limit < begin) return std::nullopt;
        if (last_block > limit) last_block = begin + (limit - begin) / blocks.step * blocks.step;
        for (std::size_t cursor = last_block, misses = 0; cursor + blocks.step <= limit && misses <= gap_blocks;) {
            cursor += blocks.step;
            if (flag(cursor, false, limit)) {
                last_block = cursor;
                misses = 0;
            } else {
                ++misses;
            }
        }
        const auto end = last_block + blocks.length;
        if (end <= begin) return std::nullopt;

        // Overall similarity, accumulated in chunks of 10 s.
        double ab = 0;
        double aa = 0;
        double bb = 0;
        const auto chunk = static_cast<std::size_t>(frames_for(10, rate));
        for (auto position = begin; position < end; position += chunk) {
            context.check();
            const auto stop = std::min(end, position + chunk);
            const auto a = band.range(position, stop);
            const auto b = band.range(position + offset, stop + offset);
            for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
                ab += static_cast<double>(a[i]) * b[i];
                aa += static_cast<double>(a[i]) * a[i];
                bb += static_cast<double>(b[i]) * b[i];
            }
        }
        if (aa <= 0 || bb <= 0) return std::nullopt;
        return Repeat{begin, end, offset, ab / std::sqrt(aa * bb)};
    }

    static PluginDescriptor make_descriptor() {
        PluginDescriptor descriptor;
        descriptor.id = "cy.duplicates";
        descriptor.version = "1.0.0";
        descriptor.kind = PluginKind::analyzer;
        descriptor.label = "Repeated passages";
        descriptor.category = "Authenticity";
        descriptor.summary = "Finds passages copied elsewhere in the same recording (copy-move edits).";
        descriptor.scope = PluginScope::selection;
        descriptor.parameters = {
            number("min_duration_s", "Minimum duration", "s", 0.2, 10, 1, "Shortest repeated passage reported."),
            number("min_gap_s", "Minimum offset", "s", 0, 60, 1, "Smallest time offset between a passage and its copy."),
            number("min_similarity", "Minimum similarity", "", 0.5, 1, 0.9, "Normalised waveform correlation required over the passage."),
            number("band_low_hz", "Band low", "Hz", 50, 2000, 300, "Lower limit of the compared band; mains hum stays below it."),
            number("band_high_hz", "Band high", "Hz", 1000, 12000, 4000, "Upper limit of the compared band."),
        };
        return descriptor;
    }
};

} // namespace

std::shared_ptr<const Plugin> make_duplicates() {
    return std::make_shared<Duplicates>();
}

} // namespace cy::audio::tools
