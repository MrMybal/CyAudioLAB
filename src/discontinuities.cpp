#include "discontinuity_options.hpp"
#include "operation_control.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>

namespace cy::audio {
namespace {

constexpr double level_floor = -160;

double power_db(double power) {
    return power > 0 ? std::max(level_floor, 10 * std::log10(power)) : level_floor;
}

struct ChannelWindow {
    double level_dbfs{};
    double high_frequency_db{};
    double step_rms{};
    double largest_step{};
    std::uint64_t step_frame{};
};

struct SignalWindow {
    FrameRange frames;
    std::vector<ChannelWindow> channels;
    std::vector<std::optional<double>> correlations;
};

SignalWindow describe_window(std::span<const float> samples, std::size_t channel_count, std::uint64_t first_frame,
    std::span<const float> previous_tail) {
    struct Accumulator {
        double sum{};
        double energy{};
        double derivative_energy{};
        double adjacent_channel_product{};
        double largest_step{};
        std::uint64_t step_frame{};
    };
    std::vector<Accumulator> stats(channel_count);
    const auto frames = samples.size() / channel_count;
    for (std::size_t frame = 0; frame < frames; ++frame) {
        if (frame % 16384 == 0) detail::check_operation_cancelled();
        const auto base = frame * channel_count;
        for (std::size_t channel = 0; channel < channel_count; ++channel) {
            auto& stat = stats[channel];
            const double value = samples[base + channel];
            if (!std::isfinite(value)) throw Error(ErrorCode::format, "Non-finite audio sample in discontinuity inspection");
            stat.sum += value;
            stat.energy += value * value;
            if (channel) stat.adjacent_channel_product += value * samples[base + channel - 1];
            if (frame || !previous_tail.empty()) {
                const double previous = frame ? samples[base - channel_count + channel] : previous_tail[channel];
                const double step = std::abs(value - previous);
                if (frame) stat.derivative_energy += step * step;
                if (step > stat.largest_step) {
                    stat.largest_step = step;
                    stat.step_frame = first_frame + frame;
                }
            }
        }
    }

    SignalWindow window{{first_frame, first_frame + frames}, {}, {}};
    window.channels.reserve(channel_count);
    window.correlations.reserve(channel_count - 1);
    const double n = static_cast<double>(frames);
    for (std::size_t channel = 0; channel < channel_count; ++channel) {
        const auto& stat = stats[channel];
        const double step_power = stat.derivative_energy / (n - 1);
        const double power = stat.energy / n;
        window.channels.push_back({power_db(power), power > 0 ? power_db(step_power / power) : level_floor,
            std::sqrt(step_power), stat.largest_step, stat.step_frame});
        if (channel) {
            const auto& other = stats[channel - 1];
            const double variance = stat.energy - stat.sum * stat.sum / n;
            const double other_variance = other.energy - other.sum * other.sum / n;
            std::optional<double> correlation;
            if (variance > 1e-20 && other_variance > 1e-20) {
                const double covariance = stat.adjacent_channel_product - stat.sum * other.sum / n;
                correlation = std::clamp(covariance / std::sqrt(variance * other_variance), -1.0, 1.0);
            }
            window.correlations.push_back(correlation);
        }
    }
    return window;
}

struct SignalCandidate {
    SignalDiscontinuity observation;
    double strength{};
};

void check_change(SignalCandidate& candidate, SignalChangeKind kind, int channel, std::optional<int> other_channel,
    double before1, double before2, double after1, double after2, double threshold) {
    const double before = (before1 + before2) / 2;
    const double after = (after1 + after2) / 2;
    const double delta = std::abs(after - before);
    // A linear drift moves about one third of the total between adjacent windows on either side.
    if (delta >= threshold && std::max(std::abs(before1 - before2), std::abs(after1 - after2)) < delta / 4
        && std::abs(after1 - before2) >= 0.8 * delta) {
        candidate.observation.changes.push_back({kind, channel, other_channel, before, after});
        candidate.strength = std::max(candidate.strength, delta / threshold);
    }
}

SignalCandidate compare_windows(const std::deque<SignalWindow>& windows, const DiscontinuityOptions& options) {
    const auto& middle = windows[2];
    SignalCandidate candidate{{middle.frames.begin + (middle.frames.end - middle.frames.begin) / 2,
        {windows.front().frames.begin, windows.back().frames.end}, {}}, 0};
    double best_step_ratio = 0;
    for (std::size_t c = 0; c < middle.channels.size(); ++c) {
        const auto& left_outer = windows[0].channels[c];
        const auto& left_inner = windows[1].channels[c];
        const auto& right_inner = windows[3].channels[c];
        const auto& right_outer = windows[4].channels[c];
        const auto& center = middle.channels[c];
        const auto channel = static_cast<int>(c);
        const bool left_active = std::min(left_outer.level_dbfs, left_inner.level_dbfs) >= options.minimum_signal_dbfs;
        const bool right_active = std::min(right_inner.level_dbfs, right_outer.level_dbfs) >= options.minimum_signal_dbfs;
        if (left_active || right_active) {
            check_change(candidate, SignalChangeKind::level, channel, {}, left_outer.level_dbfs, left_inner.level_dbfs,
                right_inner.level_dbfs, right_outer.level_dbfs, options.level_change_db);
        }
        if (left_active && right_active) {
            check_change(candidate, SignalChangeKind::high_frequency_balance, channel, {},
                left_outer.high_frequency_db, left_inner.high_frequency_db, right_inner.high_frequency_db,
                right_outer.high_frequency_db, options.high_frequency_change_db);
        }
        if (c && left_active && right_active) {
            const auto index = c - 1;
            const auto& a = windows[0].correlations[index];
            const auto& b = windows[1].correlations[index];
            const auto& d = windows[3].correlations[index];
            const auto& e = windows[4].correlations[index];
            const auto other_active = [&](std::size_t frame) {
                return windows[frame].channels[index].level_dbfs >= options.minimum_signal_dbfs;
            };
            if (a && b && d && e && other_active(0) && other_active(1) && other_active(3) && other_active(4)) {
                check_change(candidate, SignalChangeKind::channel_correlation, static_cast<int>(index), channel,
                    *a, *b, *d, *e, options.channel_correlation_change);
            }
        }

        const double baseline = std::max({left_outer.step_rms, left_inner.step_rms, right_inner.step_rms, right_outer.step_rms});
        const double ratio = center.largest_step / std::max(1e-12, baseline);
        if (center.largest_step >= options.minimum_sample_jump && ratio >= options.sample_jump_ratio) {
            candidate.observation.changes.push_back({SignalChangeKind::sample_jump, channel, {}, baseline, center.largest_step});
            candidate.strength = std::max(candidate.strength, ratio / options.sample_jump_ratio);
            if (ratio > best_step_ratio) {
                best_step_ratio = ratio;
                candidate.observation.estimated_frame = center.step_frame;
            }
        }
    }
    return candidate;
}

std::uint64_t distance(std::uint64_t a, std::uint64_t b) { return a < b ? b - a : a - b; }

class StreamInspection {
public:
    explicit StreamInspection(const DiscontinuityOptions& options) : options_(options) {}

    void observe(const AudioBlock& block) {
        ++decoded_blocks_;
        inspect_timestamp(block);
        const auto channels = static_cast<std::size_t>(block.audio.channels);
        if (!window_frames_) {
            window_frames_ = std::max<std::size_t>(2,
                static_cast<std::size_t>(std::lround(block.audio.sample_rate * options_.signal_window_seconds)));
            if (window_frames_ > pending_.max_size() / channels) {
                throw Error(ErrorCode::invalid_argument, "Discontinuity window is too large for this stream");
            }
            pending_.reserve(window_frames_ * channels);
        }
        const auto size = window_frames_ * channels;
        auto input = block.audio.interleaved;
        auto cursor = block.first_frame;
        while (!input.empty()) {
            if (pending_.empty()) window_start_ = cursor;
            const auto count = std::min(size - pending_.size(), input.size());
            const auto batch = input.first(count);
            pending_.insert(pending_.end(), batch.begin(), batch.end());
            input = input.subspan(count);
            cursor += count / channels;
            if (pending_.size() != size) continue;
            windows_.push_back(describe_window(pending_, channels, window_start_, previous_tail_));
            previous_tail_.assign(pending_.end() - static_cast<std::ptrdiff_t>(channels), pending_.end());
            pending_.clear();
            if (windows_.size() == 5) {
                auto candidate = compare_windows(windows_, options_);
                windows_.pop_front();
                if (!candidate.observation.changes.empty()) add_signal(std::move(candidate));
            }
        }
    }

    DiscontinuityReport finish(DecodeResult source) {
        const auto timing_count = timing_.size();
        for (auto& candidate : signal_) {
            detail::check_operation_cancelled();
            auto& observation = candidate.observation;
            const auto frame = observation.estimated_frame;
            const auto begin = timing_.begin();
            const auto end = begin + static_cast<std::ptrdiff_t>(timing_count);
            auto nearest = std::ranges::lower_bound(begin, end, frame, {}, &Discontinuity::frame);
            if (nearest != begin && (nearest == end || distance((nearest - 1)->frame, frame) <= distance(nearest->frame, frame))) {
                --nearest;
            }
            if (nearest != end && distance(nearest->frame, frame) <= window_frames_) {
                if (!nearest->signal || distance(nearest->frame, nearest->signal->estimated_frame) > distance(nearest->frame, frame)) {
                    nearest->signal = std::move(observation);
                }
            } else {
                timing_.push_back({frame, {}, std::move(observation)});
            }
        }
        std::ranges::stable_sort(timing_, {}, &Discontinuity::frame);
        return {std::move(source), decoded_blocks_, timestamped_blocks_, timestamp_comparisons_, std::move(timing_)};
    }

private:
    void inspect_timestamp(const AudioBlock& block) {
        const auto timestamp = block.source_timestamp_seconds;
        const double resolution = block.source_timestamp_resolution_seconds.value_or(0);
        if (timestamp) {
            ++timestamped_blocks_;
            if (previous_expected_) {
                ++timestamp_comparisons_;
                const double rounding = std::numeric_limits<double>::epsilon()
                    * 4 * std::max(1.0, std::max(std::abs(*timestamp), std::abs(*previous_expected_)));
                const double tolerance = std::max(options_.timestamp_tolerance_seconds,
                    std::max(resolution, previous_resolution_)) + rounding;
                const double delta = *timestamp - *previous_expected_;
                if (std::abs(delta) > tolerance) {
                    timing_.push_back({block.first_frame, TimestampDiscontinuity{*previous_expected_, *timestamp, delta}, {}});
                }
            }
            previous_expected_ = *timestamp + static_cast<double>(block.audio.frame_count()) / block.audio.sample_rate;
        } else {
            previous_expected_.reset();
        }
        previous_resolution_ = resolution;
    }

    void add_signal(SignalCandidate candidate) {
        if (!signal_.empty() && distance(signal_.back().observation.estimated_frame, candidate.observation.estimated_frame) <= window_frames_) {
            if (candidate.strength > signal_.back().strength) signal_.back() = std::move(candidate);
        } else {
            signal_.push_back(std::move(candidate));
        }
    }

    const DiscontinuityOptions& options_;
    std::uint64_t decoded_blocks_{};
    std::uint64_t timestamped_blocks_{};
    std::uint64_t timestamp_comparisons_{};
    std::optional<double> previous_expected_;
    double previous_resolution_{};
    std::size_t window_frames_{};
    std::uint64_t window_start_{};
    std::vector<float> pending_;
    std::vector<float> previous_tail_;
    std::deque<SignalWindow> windows_;
    std::vector<Discontinuity> timing_;
    std::vector<SignalCandidate> signal_;
};

} // namespace

bool detail::valid_discontinuity_thresholds(const DiscontinuityOptions& options) {
    const auto positive = [](double value) { return std::isfinite(value) && value > 0; };
    return positive(options.timestamp_tolerance_seconds)
        && options.signal_window_seconds >= 0.005 && options.signal_window_seconds <= 1
        && positive(options.level_change_db) && positive(options.high_frequency_change_db)
        && options.channel_correlation_change > 0 && options.channel_correlation_change <= 2
        && positive(options.sample_jump_ratio) && positive(options.minimum_sample_jump)
        && options.minimum_signal_dbfs > level_floor && options.minimum_signal_dbfs <= 0;
}

DiscontinuityReport inspect_discontinuities(const std::filesystem::path& file, const DiscontinuityOptions& options) {
    if (!detail::valid_discontinuity_thresholds(options)) {
        throw Error(ErrorCode::invalid_argument, "Invalid discontinuity inspection options");
    }
    StreamInspection inspection(options);
    auto source = decode_blocks(file, [&inspection](const AudioBlock& block) {
        inspection.observe(block);
        return true;
    }, options.decode);
    return inspection.finish(std::move(source));
}

} // namespace cy::audio
