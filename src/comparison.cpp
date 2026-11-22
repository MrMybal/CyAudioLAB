#include "comparison_options.hpp"
#include "operation_control.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace cy::audio {
namespace {

using Index = std::int64_t;
using Signal = std::span<const float>;
constexpr std::size_t signature_intervals = 6;
constexpr std::size_t maximum_bucket_size = 32;

struct Span {
    Index begin{};
    Index end{};
    [[nodiscard]] Index size() const { return end - begin; }
};

struct Match {
    Span reference;
    Index offset{};
    double correlation{};
    [[nodiscard]] Span compared() const { return {reference.begin + offset, reference.end + offset}; }
};

struct Settings {
    int rate;
    Index seed_size;
    Index extension_size;
    Index smallest_extension;
    Index minimum_match;
    Index minimum_change;
    double correlation;
    double bin_width;
};

Settings settings(const ComparisonOptions& options) {
    const int rate = options.analysis_sample_rate;
    if (!detail::valid_comparison_options(options)) {
        throw Error(ErrorCode::invalid_argument, "Invalid recording comparison options");
    }
    const Index seed = rate / 25;
    return {rate, seed, rate / 50, rate / 400,
        std::max(seed, static_cast<Index>(std::ceil(options.minimum_match_seconds * rate))),
        static_cast<Index>(std::ceil(options.minimum_change_seconds * rate)), options.minimum_correlation, rate * 0.000375};
}

AudioBuffer prepare(AudioView input, ChannelSelection channel, int rate) {
    auto mono = select_audio(input, {{}, channel});
    if (mono.sample_rate == rate) return mono;
    return resample(mono.view(), rate);
}

std::vector<double> crossings(Signal input, int rate) {
    std::vector<double> positions;
    if (input.empty()) return positions;
    // Remove a slow DC estimate so the landmarks survive a constant offset as well as gain changes.
    const double alpha = 1.0 / (0.04 * rate);
    double mean = input.front();
    double previous = 0;
    for (std::size_t i = 1; i < input.size(); ++i) {
        if (i % 16384 == 0) detail::check_operation_cancelled();
        const double value = static_cast<double>(input[i]) - mean;
        mean += alpha * value;
        const double slope = value - previous;
        if (((previous < 0 && value >= 0) || (previous >= 0 && value < 0)) && std::abs(slope) > 1e-6) {
            positions.push_back(static_cast<double>(i - 1) - previous / slope);
        }
        previous = value;
    }
    return positions;
}

// Hash durations between neighboring zero crossings on two quantization grids.
// A hash only proposes a candidate. The waveform must independently verify it.
std::optional<std::uint64_t> signature(std::span<const double> points, double step, bool staggered) {
    std::uint64_t hash = staggered ? 1 : 0;
    for (std::size_t i = 1; i < points.size(); ++i) {
        const double bin = (points[i] - points[i - 1]) / step + (staggered ? 0.5 : 0.0);
        if (bin >= 256) return {};
        hash = (hash << 8) | static_cast<std::uint64_t>(bin);
    }
    return hash;
}

struct Delay {
    Index whole{};
    double fraction{};

    explicit Delay(double seconds_in_samples)
        : whole(static_cast<Index>(std::floor(seconds_in_samples))), fraction(seconds_in_samples - static_cast<double>(whole)) {
        if (fraction < 1e-9) fraction = 0;
    }

    [[nodiscard]] Index rounded() const { return whole + (fraction >= 0.5 ? 1 : 0); }
    [[nodiscard]] Span bounds(Signal reference, Signal compared) const {
        const auto paired_end = static_cast<Index>(compared.size()) - whole - (fraction > 0 ? 1 : 0);
        return {std::max<Index>(0, -whole), std::min(static_cast<Index>(reference.size()), paired_end)};
    }
};

struct Similarity {
    double signed_correlation{};
    bool both_quiet{};
};

Similarity compare_waveform(Signal reference, Signal compared, Span interval, Delay delay) {
    double sum_x = 0;
    double sum_y = 0;
    double energy_x = 0;
    double energy_y = 0;
    double product = 0;
    auto x = reference.data() + interval.begin;
    auto y = compared.data() + (interval.begin + delay.whole);
    for (Index i = 0; i < interval.size(); ++i) {
        if (i % 16384 == 0) detail::check_operation_cancelled();
        const double a = x[i];
        const double b = delay.fraction > 0 ? std::lerp(static_cast<double>(y[i]), static_cast<double>(y[i + 1]), delay.fraction)
            : static_cast<double>(y[i]);
        sum_x += a;
        sum_y += b;
        energy_x += a * a;
        energy_y += b * b;
        product += a * b;
    }
    const auto count = static_cast<double>(interval.size());
    const auto variance_x = energy_x - sum_x * sum_x / count;
    const auto variance_y = energy_y - sum_y * sum_y / count;
    constexpr double minimum_variance_per_sample = 1e-9;
    const bool quiet_x = variance_x <= count * minimum_variance_per_sample;
    const bool quiet_y = variance_y <= count * minimum_variance_per_sample;
    if (quiet_x || quiet_y) return {0, quiet_x && quiet_y};
    const auto correlation = (product - sum_x * sum_y / count) / (std::sqrt(variance_x) * std::sqrt(variance_y));
    return {std::clamp(correlation, -1.0, 1.0), false};
}

Index extend_match(Signal reference, Signal compared, Delay delay, Index edge, Index limit, int direction,
    double polarity, const Settings& config) {
    Index block_size = config.extension_size;
    Index last_signal_edge = edge;
    while (edge != limit) {
        detail::check_operation_cancelled();
        const Index size = std::min(block_size, std::abs(limit - edge));
        if (size < 2) break;
        const Index next = edge + direction * size;
        const Span range{std::min(edge, next), std::max(edge, next)};
        const auto similarity = compare_waveform(reference, compared, range, delay);
        if (polarity * similarity.signed_correlation >= config.correlation || similarity.both_quiet) {
            edge = next;
            if (!similarity.both_quiet) last_signal_edge = edge;
        } else {
            block_size = size / 2;
            if (block_size < config.smallest_extension) break;
        }
    }
    return edge == limit ? edge : last_signal_edge;
}

std::optional<Match> verify_anchor(Signal reference, Signal compared, double ref_crossing, double delay,
    const Settings& config) {
    double strongest = 0;
    Delay best(delay);
    Span seed;
    for (double adjustment : {0.0, -0.5, 0.5, -1.0, 1.0}) {
        const Delay trial(delay + adjustment);
        const auto limits = trial.bounds(reference, compared);
        if (limits.size() < config.seed_size) continue;
        const auto start = std::clamp(static_cast<Index>(std::llround(ref_crossing)) - config.seed_size / 2,
            limits.begin, limits.end - config.seed_size);
        const Span window{start, start + config.seed_size};
        const auto similarity = compare_waveform(reference, compared, window, trial).signed_correlation;
        if (std::abs(similarity) > std::abs(strongest)) {
            strongest = similarity;
            best = trial;
            seed = window;
        }
    }
    if (std::abs(strongest) < config.correlation) return {};
    const auto bounds = best.bounds(reference, compared);
    const double polarity = strongest < 0 ? -1 : 1;
    const auto begin = extend_match(reference, compared, best, seed.begin, bounds.begin, -1, polarity, config);
    const auto end = extend_match(reference, compared, best, seed.end, bounds.end, 1, polarity, config);
    if (end - begin < config.minimum_match) return {};
    return Match{{begin, end}, best.rounded(), std::abs(strongest)};
}

std::vector<Match> find_matches(Signal reference, Signal compared, const Settings& config) {
    const auto target = crossings(compared, config.rate);
    std::unordered_map<std::uint64_t, std::vector<double>> index;
    for (std::size_t i = 0; i + signature_intervals < target.size(); ++i) {
        if (i % 1024 == 0) detail::check_operation_cancelled();
        const auto points = std::span(target).subspan(i, signature_intervals + 1);
        for (bool staggered : {false, true}) {
            const auto key = signature(points, config.bin_width, staggered);
            if (!key) continue;
            auto& bucket = index[*key];
            if (bucket.size() <= maximum_bucket_size) bucket.push_back(points.front());
        }
    }

    std::vector<Match> matches;
    std::unordered_map<Index, Index> covered_until;
    const auto source = crossings(reference, config.rate);
    const auto anchors = source.size() - std::min(source.size(), static_cast<std::size_t>(signature_intervals));
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::items, anchors, 1024);
    for (std::size_t i = 0; i + signature_intervals < source.size(); ++i) {
        progress.update(i);
        const auto points = std::span(source).subspan(i, signature_intervals + 1);
        const auto frame = static_cast<Index>(std::llround(points.front()));
        for (bool staggered : {false, true}) {
            const auto key = signature(points, config.bin_width, staggered);
            if (!key) continue;
            const auto hit = index.find(*key);
            if (hit == index.end() || hit->second.size() > maximum_bucket_size) continue;
            for (double crossing : hit->second) {
                const double delay = crossing - points.front();
                const auto center = static_cast<Index>(std::llround(delay));
                const auto covered = covered_until.find(center);
                if (covered != covered_until.end() && frame < covered->second) continue;
                const auto match = verify_anchor(reference, compared, points.front(), delay, config);
                if (match) {
                    matches.push_back(*match);
                    // Nearby integer estimates refer to the same verified sub-sample alignment.
                    for (Index neighbor = center - 1; neighbor <= center + 1; ++neighbor) {
                        auto& end = covered_until[neighbor];
                        end = std::max(end, match->reference.end);
                    }
                }
            }
        }
    }
    progress.finish(anchors);
    return matches;
}

std::vector<Match> ordered_matches(std::vector<Match>& matches, const Settings& config) {
    std::ranges::sort(matches, [](const Match& a, const Match& b) {
        if (a.reference.begin != b.reference.begin) return a.reference.begin < b.reference.begin;
        return a.compared().begin < b.compared().begin;
    });
    std::vector<Index> score(matches.size());
    std::vector<std::size_t> predecessor(matches.size(), matches.size());
    std::size_t best = 0;
    for (std::size_t i = 0; i < matches.size(); ++i) {
        detail::check_operation_cancelled();
        const auto& current = matches[i];
        score[i] = current.reference.size();
        for (std::size_t j = 0; j < i; ++j) {
            if (j % 16384 == 0) detail::check_operation_cancelled();
            const auto& previous = matches[j];
            if (current.reference.end <= previous.reference.end || current.compared().end <= previous.compared().end) continue;
            const auto overlap = std::max({Index{0}, previous.reference.end - current.reference.begin,
                previous.compared().end - current.compared().begin});
            if (overlap > config.extension_size) continue;
            const auto candidate = score[j] + current.reference.size() - overlap;
            if (candidate > score[i]) {
                score[i] = candidate;
                predecessor[i] = j;
            }
        }
        if (score[i] > score[best]) best = i;
    }
    std::vector<Match> path;
    for (auto i = best; i < matches.size(); i = predecessor[i]) path.push_back(matches[i]);
    std::ranges::reverse(path);
    for (std::size_t i = 1; i < path.size(); ++i) {
        auto& previous = path[i - 1];
        auto& current = path[i];
        const auto overlap = std::max({Index{0}, previous.reference.end - current.reference.begin,
            previous.compared().end - current.compared().begin});
        previous.reference.end -= overlap / 2;
        current.reference.begin += overlap - overlap / 2;
    }
    return path;
}

FrameRange native_range(Span range, AudioView original, int analysis_rate) {
    auto convert = [original, analysis_rate](Index frame) {
        const auto mapped = std::round(static_cast<long double>(frame) * original.sample_rate / analysis_rate);
        return static_cast<std::uint64_t>(std::clamp(mapped, 0.0L, static_cast<long double>(original.frame_count())));
    };
    return {convert(range.begin), convert(range.end)};
}

std::vector<Match> repetitions(const std::vector<Match>& candidates, const std::vector<Match>& path, Index minimum) {
    std::vector<Match> copies;
    for (const auto& match : candidates) {
        detail::check_operation_cancelled();
        const auto first = std::ranges::partition_point(path, [&](const auto& primary) {
            return primary.reference.end <= match.reference.begin;
        });
        for (auto i = first; i != path.end() && i->reference.begin < match.reference.end; ++i) {
            if (std::abs(i->offset - match.offset) < minimum) continue;
            const Span overlap{std::max(match.reference.begin, i->reference.begin), std::min(match.reference.end, i->reference.end)};
            if (overlap.size() >= minimum) copies.push_back({overlap, match.offset, match.correlation});
        }
    }
    // Merge adjacent support for the same placement before subtracting it from the compared gaps.
    std::ranges::sort(copies, [](const Match& a, const Match& b) {
        if (a.offset != b.offset) return a.offset < b.offset;
        return a.reference.begin < b.reference.begin;
    });
    std::vector<Match> merged;
    for (const auto& copy : copies) {
        if (!merged.empty() && copy.offset == merged.back().offset && copy.reference.begin <= merged.back().reference.end) {
            merged.back().reference.end = std::max(merged.back().reference.end, copy.reference.end);
        } else {
            merged.push_back(copy);
        }
    }
    std::ranges::sort(merged, [](const Match& a, const Match& b) {
        if (a.compared().begin != b.compared().begin) return a.compared().begin < b.compared().begin;
        return a.reference.size() > b.reference.size();
    });
    return merged;
}

} // namespace

bool detail::valid_comparison_options(const ComparisonOptions& options) {
    const int rate = options.analysis_sample_rate;
    const auto valid_duration = [rate](double seconds) {
        return std::isfinite(seconds) && seconds > 0 &&
            seconds * rate < static_cast<double>(std::numeric_limits<Index>::max() / 4);
    };
    return rate >= 2000 && rate <= 48000 && options.minimum_correlation > 0 && options.minimum_correlation <= 1 &&
        valid_duration(options.minimum_match_seconds) && valid_duration(options.minimum_change_seconds);
}

ComparisonReport compare_recordings(AudioView reference, AudioView compared, const ComparisonOptions& options) {
    const auto config = settings(options);
    const auto ref_signal = prepare(reference, options.reference_channel, config.rate);
    const auto cmp_signal = prepare(compared, options.compared_channel, config.rate);
    const auto ref_size = static_cast<Index>(ref_signal.interleaved.size());
    const auto cmp_size = static_cast<Index>(cmp_signal.interleaved.size());
    ComparisonReport report{reference.sample_rate, compared.sample_rate, {}, {}, {}};
    if (std::min(ref_size, cmp_size) < config.minimum_match) return report;
    auto candidates = find_matches(ref_signal.interleaved, cmp_signal.interleaved, config);
    if (candidates.empty()) return report;

    const auto path = ordered_matches(candidates, config);
    const auto copies = repetitions(candidates, path, config.minimum_change);
    report.initial_offset_seconds = static_cast<double>(path.front().offset) / config.rate;
    Index reference_cursor = 0;
    Index compared_cursor = 0;
    std::size_t first_possible_copy = 0;
    const auto finish_gap = [&](Index reference_end, Index compared_end) {
        if (reference_end - reference_cursor >= config.minimum_change) {
            report.changes.push_back({ComparisonChangeKind::missing,
                native_range({reference_cursor, reference_end}, reference, config.rate), {}, {}});
        }
        const auto add = [&](Span gap) {
            if (gap.size() >= config.minimum_change) {
                report.changes.push_back({ComparisonChangeKind::added, {}, native_range(gap, compared, config.rate), {}});
            }
        };
        while (first_possible_copy < copies.size() && copies[first_possible_copy].compared().end <= compared_cursor) ++first_possible_copy;
        for (std::size_t i = first_possible_copy; i < copies.size() && copies[i].compared().begin < compared_end; ++i) {
            const auto& copy = copies[i];
            const auto interval = copy.compared();
            const Span repeated{std::max(compared_cursor, interval.begin), std::min(compared_end, interval.end)};
            if (repeated.size() < config.minimum_change) continue;
            add({compared_cursor, repeated.begin});
            report.changes.push_back({ComparisonChangeKind::repeated,
                native_range({repeated.begin - copy.offset, repeated.end - copy.offset}, reference, config.rate),
                native_range(repeated, compared, config.rate), copy.correlation});
            compared_cursor = repeated.end;
        }
        add({compared_cursor, compared_end});
    };

    for (const auto& match : path) {
        detail::check_operation_cancelled();
        const auto other = match.compared();
        finish_gap(match.reference.begin, other.begin);
        report.aligned.push_back({native_range(match.reference, reference, config.rate),
            native_range(other, compared, config.rate), match.correlation});
        reference_cursor = match.reference.end;
        compared_cursor = other.end;
    }
    finish_gap(ref_size, cmp_size);
    return report;
}

ComparisonReport compare_recordings(const std::filesystem::path& reference, const std::filesystem::path& compared,
    const ComparisonOptions& options, const DecodeOptions& reference_decode, const DecodeOptions& compared_decode) {
    const auto source = decode(reference, reference_decode);
    const auto copy = decode(compared, compared_decode);
    return compare_recordings(source.audio.view(), copy.audio.view(), options);
}

} // namespace cy::audio
