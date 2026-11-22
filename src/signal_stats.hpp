#pragma once

#include <cy_audio_lab/analysis.hpp>

#include <algorithm>
#include <cmath>

namespace cy::audio::detail {

inline bool valid_full_scale_threshold(double threshold) {
    return std::isfinite(threshold) && threshold > 0;
}

class SignalStatsAccumulator {
public:
    // The caller supplies finite PCM and a validated threshold.
    void add(double value, double threshold) {
        const auto absolute = std::abs(value);
        ++frames_;
        peak_ = std::max(peak_, absolute);
        sum_ += value;
        energy_ += value * value;
        full_scale_samples_ += absolute >= threshold ? 1U : 0U;
    }

    [[nodiscard]] SignalStats finish() const {
        if (!frames_) return {};
        const auto count = static_cast<double>(frames_);
        return {frames_, peak_, std::sqrt(energy_ / count), sum_ / count, full_scale_samples_};
    }

private:
    std::uint64_t frames_{};
    double peak_{};
    double sum_{};
    double energy_{};
    std::uint64_t full_scale_samples_{};
};

} // namespace cy::audio::detail
