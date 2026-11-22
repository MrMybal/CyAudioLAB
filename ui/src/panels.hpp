#pragma once

#include <cy_audio_lab_ui/workbench.hpp>

namespace cy::audio::ui::detail {

inline constexpr const char* absent = "—";
[[nodiscard]] std::string tr(const char* message);
[[nodiscard]] std::string label(const char* message);
void display(std::string_view text);
void field(const char* label, std::string_view value);
void frame_field(const char* label, FrameRange frames);
[[nodiscard]] std::string path_text(const std::filesystem::path& path);
[[nodiscard]] const char* tool_label(Tool tool) noexcept;
void progress(const Progress* value);

} // namespace cy::audio::ui::detail
