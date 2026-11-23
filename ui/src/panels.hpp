#pragma once

#include <cy_audio_lab_ui/workbench.hpp>

#include <cctype>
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
    excerpt, filtered_excerpt, plugin, processed_excerpt
};
inline constexpr int result_kind_count = 14;
[[nodiscard]] const char* result_kind_label(ResultKind kind) noexcept;

struct ResultRef {
    ResultKind kind{};
    std::size_t index{};
    std::string id;
    const char* title{};   // English.
    std::string title_text; // Plugin label, English, used instead of title when set.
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

// Plugins (plugins_ui.cpp).
void tool_input_row(ToolInput input, const WorkbenchData& data, std::vector<Request>& requests, bool required);
[[nodiscard]] std::string plugin_text(std::string_view english);
void plugin_tool_rows(WorkbenchState& state, const WorkbenchData& data, const cyui::TextFilter& filter);
// Draws the card of the selected analysis plugin. Returns false when no plugin is selected.
bool plugin_card(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests);
[[nodiscard]] std::optional<Request> plugin_request(const WorkbenchState& state, const WorkbenchData& data);
// Listening options with the enabled chain steps, completed with the band, regions and noise sample.
[[nodiscard]] ListeningOptions resolved_listening(const WorkbenchState& state, const WorkbenchData& data);
void processing_chain(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests);
void region_section(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests);
[[nodiscard]] std::vector<TrackOverlay> overlay_tracks(const WorkbenchState& state, const WorkbenchData& data);
void plugin_result_detail(const CaseDocument& document, const RecordedPluginAnalysis& record, DetailContext context);
void processed_detail(const CaseDocument& document, const RecordedProcessedExcerpt& record, DetailContext context);
[[nodiscard]] inline std::string result_title(const ResultRef& ref) {
    return ref.title_text.empty() ? tr(ref.title) : plugin_text(ref.title_text);
}

// Upper case for overlines, including the Latin-1 accented letters of UTF-8 text (é → É).
[[nodiscard]] inline std::string upper_text(std::string value) {
    for (std::size_t i = 0; i < value.size(); ++i) {
        const auto c = static_cast<unsigned char>(value[i]);
        if (c == 0xC3 && i + 1 < value.size()) {
            const auto next = static_cast<unsigned char>(value[i + 1]);
            if (next >= 0xA0 && next <= 0xBE && next != 0xB7) value[i + 1] = static_cast<char>(next - 0x20);
            ++i;
        } else if (c < 0x80) {
            value[i] = static_cast<char>(std::toupper(c));
        }
    }
    return value;
}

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
