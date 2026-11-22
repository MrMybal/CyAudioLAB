#pragma once

#include <cy_audio_lab/analysis.hpp>

namespace cy::audio::detail {

[[nodiscard]] bool valid_comparison_options(const ComparisonOptions& options);

} // namespace cy::audio::detail
