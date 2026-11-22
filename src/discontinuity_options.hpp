#pragma once

#include <cy_audio_lab/analysis.hpp>

namespace cy::audio::detail {

[[nodiscard]] bool valid_discontinuity_thresholds(const DiscontinuityOptions& options);

} // namespace cy::audio::detail
