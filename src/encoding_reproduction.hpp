#pragma once

#include <cy_audio_lab/evidence.hpp>

namespace cy::audio::detail {

enum class EncodingInspector { wave, mp3, mp3_comparison };

inline constexpr std::array<std::string_view, 3> encoding_analyzer_ids{"wave_container", "mp3_encoding", "mp3_encoding_comparison"};

[[nodiscard]] WaveContainerInspection inspect_wave_container(const std::filesystem::path& file);

} // namespace cy::audio::detail
