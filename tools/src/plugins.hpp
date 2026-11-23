#pragma once

#include <cy_audio_lab/plugin.hpp>

#include <memory>

namespace cy::audio::tools {

// Group "restoration" (tools/src/restoration/).
[[nodiscard]] std::shared_ptr<const Plugin> make_dehum();
[[nodiscard]] std::shared_ptr<const Plugin> make_denoise();
[[nodiscard]] std::shared_ptr<const Plugin> make_equalizer();
[[nodiscard]] std::shared_ptr<const Plugin> make_dynamics();
[[nodiscard]] std::shared_ptr<const Plugin> make_declick();
[[nodiscard]] std::shared_ptr<const Plugin> make_declip();
[[nodiscard]] std::shared_ptr<const Plugin> make_stereo();
[[nodiscard]] std::shared_ptr<const Plugin> make_reference_cancel();
[[nodiscard]] std::shared_ptr<const Plugin> make_spectral_region();
[[nodiscard]] std::shared_ptr<const Plugin> make_hpss();

// Group "forensics" (tools/src/forensics/).
[[nodiscard]] std::shared_ptr<const Plugin> make_compression_history();
[[nodiscard]] std::shared_ptr<const Plugin> make_noise_floor();
[[nodiscard]] std::shared_ptr<const Plugin> make_duplicates();
[[nodiscard]] std::shared_ptr<const Plugin> make_echo();
[[nodiscard]] std::shared_ptr<const Plugin> make_ltas();

// Group "inspection" (tools/src/inspection/).
[[nodiscard]] std::shared_ptr<const Plugin> make_container();
[[nodiscard]] std::shared_ptr<const Plugin> make_speech_activity();
[[nodiscard]] std::shared_ptr<const Plugin> make_voice();
[[nodiscard]] std::shared_ptr<const Plugin> make_impulses();
[[nodiscard]] std::shared_ptr<const Plugin> make_region_measure();
[[nodiscard]] std::shared_ptr<const Plugin> make_loudness();
[[nodiscard]] std::shared_ptr<const Plugin> make_stereo_field();
[[nodiscard]] std::shared_ptr<const Plugin> make_tone();

} // namespace cy::audio::tools
