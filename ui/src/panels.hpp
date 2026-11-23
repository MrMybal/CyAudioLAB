#pragma once

#include <cy_audio_lab_ui/workbench.hpp>

#include <functional>

namespace cy::audio::ui::detail {

inline constexpr const char* absent = "—";

[[nodiscard]] std::string tr(const char* message);
[[nodiscard]] std::string label(const char* message);
// Translated label with an explicit stable ID: "Texte traduit###id".
[[nodiscard]] std::string label(const char* message, const char* id);

void display(std::string_view text);
void field(const char* label, std::string_view value);
void field_mono(const char* label, std::string_view value);
void frame_field(const char* label, FrameRange frames);
void time_field(const char* label, FrameRange frames, int sample_rate);
[[nodiscard]] std::string path_text(const std::filesystem::path& path);
[[nodiscard]] const char* tool_label(Tool tool) noexcept;
[[nodiscard]] std::string number(double value);
[[nodiscard]] std::string number(std::optional<double> value);
[[nodiscard]] std::string fixed(double value, int decimals);
[[nodiscard]] std::string hz(double value);
[[nodiscard]] std::string dbfs(double linear);
[[nodiscard]] std::string range_text(FrameRange frames, int sample_rate);
[[nodiscard]] std::string range_text(const std::optional<FrameRange>& frames, int sample_rate);
[[nodiscard]] std::string short_hash(std::string_view sha256);
[[nodiscard]] std::string stage_text(const Progress* value);
[[nodiscard]] float progress_fraction(const Progress* value);
[[nodiscard]] std::string progress_count(const Progress* value);
[[nodiscard]] std::string channel_text(const ChannelSelection& channel);
void progress(const Progress* value);
// Editable std::string with ImGui's resize callback.
bool input_text(const char* id, std::string& text, const char* hint = nullptr, bool multiline = false, float height = 0);
// A small status pill drawn inline.
void status_badge(const char* english, cyui::Tone tone);

[[nodiscard]] const AudioTrack* find_track(const SourceFile& source, int stream) noexcept;
[[nodiscard]] const SourceFile* find_source(const CaseDocument& document, std::string_view sha256) noexcept;
[[nodiscard]] int sample_rate_of(const CaseDocument& document, std::string_view sha256, int stream) noexcept;

enum class ResultKind {
    analysis, channel_stats, discontinuities, comparison, encoding, lsb, enf, dtmf, c2pa, speech,
    excerpt, filtered_excerpt
};
inline constexpr int result_kind_count = 12;
[[nodiscard]] const char* result_kind_label(ResultKind kind) noexcept;

struct ResultRef {
    ResultKind kind{};
    std::size_t index{};
    std::string id;
    const char* title{};   // English.
    const char* icon{};
    std::string source;    // SHA-256 of the analysed source.
    int stream{};
    std::optional<FrameRange> frames;
    std::string summary;   // Already translated.
    cyui::Tone tone{cyui::Tone::neutral};
};
[[nodiscard]] std::vector<ResultRef> collect_results(const CaseDocument& document);
[[nodiscard]] std::vector<Marker> collect_markers(const CaseDocument& document, std::string_view sha256, int stream);
[[nodiscard]] const CaseAnalysisReplay* find_replay(const CaseReplayReport* replay, std::string_view id) noexcept;
[[nodiscard]] const char* replay_status_label(CaseReplayStatus status) noexcept;
[[nodiscard]] cyui::Tone replay_status_tone(CaseReplayStatus status) noexcept;

// Focuses the signal page on a range: selection, view and a detail load when the display misses it.
void focus_range(WorkbenchState& state, const WorkbenchData& data, FrameRange frames, std::vector<Request>& requests);

struct DetailContext {
    WorkbenchState* state{};       // Null in the stateless panels.
    const WorkbenchData* data{};   // Null in the stateless panels.
    std::vector<Request>* requests{};
};
void draw_result_detail(const CaseDocument& document, const ResultRef& result, DetailContext context);

// Pages implemented in separate files.
void results_page(WorkbenchState& state, const WorkbenchData& data, std::vector<Request>& requests);
void integrity_page(WorkbenchState& state, const WorkbenchData& data, std::vector<Request>& requests);

// The navigator above the detailed views. Returns a range to load, if the user picked one.
[[nodiscard]] std::optional<FrameRange> draw_navigator(const char* id, const SignalOverview& overview,
    std::optional<FrameRange> loaded, std::optional<FrameRange> selection, std::optional<std::uint64_t> playhead,
    std::span<const Marker> markers);
[[nodiscard]] ImU32 marker_colour(MarkerKind kind);
[[nodiscard]] const char* marker_label(MarkerKind kind) noexcept;

} // namespace cy::audio::ui::detail
