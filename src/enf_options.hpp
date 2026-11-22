#pragma once

#include <cy_audio_lab/analysis.hpp>

#include <cmath>

namespace cy::audio::detail {

struct EnfGrid {
    std::size_t window_frames{};
    std::size_t hop_frames{};
};

[[nodiscard]] std::optional<EnfGrid> enf_grid(const EnfOptions& options, int sample_rate);

inline bool usable_enf_frequency(std::optional<double> hz) {
    return !hz || (std::isfinite(*hz) && *hz > 0);
}

inline bool same_enf_cadence(double reference_seconds, std::size_t hop_frames, int sample_rate) {
    const auto trace_seconds = static_cast<double>(hop_frames) / sample_rate;
    return std::isfinite(reference_seconds) && std::abs(reference_seconds - trace_seconds) <= trace_seconds * 1e-9;
}

} // namespace cy::audio::detail
