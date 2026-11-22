#pragma once

#include <cy_audio_lab/analysis.hpp>

namespace cy::audio::detail {

inline constexpr std::string_view dtmf_symbols = "123A456B789C*0#D";

[[nodiscard]] std::optional<std::size_t> dtmf_window_frames(const DtmfOptions& options, int sample_rate);
[[nodiscard]] std::vector<DtmfEvent> detect_dtmf_with_options(AudioView audio, const Selection& selection,
    const DtmfOptions& options);

} // namespace cy::audio::detail
