#pragma once

#include <cy_audio_lab/plugin.hpp>

namespace cy::audio::tools {

// Version of the built-in toolkit. Each plugin carries its own algorithm version.
[[nodiscard]] std::string_view toolkit_version() noexcept;
// Version of the CyDSP library the toolkit was built with.
[[nodiscard]] std::string_view dsp_version() noexcept;

// Adds every built-in analysis and processing plugin to the registry.
void register_builtin_plugins(PluginRegistry& registry);

} // namespace cy::audio::tools
