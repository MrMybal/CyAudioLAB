#pragma once

#include <cy_audio_lab/cy_audio_lab.hpp>
#include <cyui/modules/AudioViews.h>

#include <array>
#include <filesystem>
#include <map>
#include <span>
#include <variant>

namespace cy::audio::ui {

enum class Tool {
    signal_preview, spectral_peaks, welch, channel_stats, anomalies, discontinuities, comparison,
    container_encoding, lsb, enf, dtmf, c2pa, synthetic_speech, filtered_excerpt, channel_excerpt
};

inline constexpr std::array default_tools{Tool::signal_preview, Tool::spectral_peaks, Tool::welch, Tool::channel_stats,
    Tool::anomalies, Tool::discontinuities, Tool::comparison, Tool::container_encoding, Tool::lsb, Tool::enf,
    Tool::dtmf, Tool::c2pa, Tool::synthetic_speech, Tool::filtered_excerpt, Tool::channel_excerpt};

// Which part of the active track a tool reads.
enum class ToolScope {
    selection,  // The selected frame range, or the whole track.
    from_start, // Frame zero up to the end of the selection, or the whole track.
    whole_file  // The complete file, whatever the selection.
};

// Additional files that some tools read. The host owns the paths and the file dialogs.
enum class ToolInput { comparison, enf_reference, c2pa_sidecar, plugin_reference };

struct ToolInfo {
    Tool tool{};
    const char* label{};       // English, translated when drawn.
    const char* category{};    // English, translated when drawn.
    const char* summary{};     // English, translated when drawn.
    const char* icon{};        // cyui::icon glyph.
    ToolScope scope{ToolScope::selection};
    bool uses_channel{true};
    bool uses_fft{};
    bool uses_band{};          // Accepts an optional frequency band.
    bool requires_band{};
    std::optional<ToolInput> input;
    bool input_required{};
};

[[nodiscard]] const ToolInfo& tool_info(Tool tool) noexcept;
// Every tool, grouped by category in display order.
[[nodiscard]] std::span<const ToolInfo> tool_catalog() noexcept;

struct AnalysisRequest {
    Tool tool{Tool::signal_preview};
    int stream_index{};
    std::optional<FrameRange> frames; // Empty selects the whole stream.
    ChannelSelection channel;
    FourierOptions fourier;
    std::optional<FrequencyBand> band;
};

enum class FileAction {
    open_audio, open_case, save_case, replay_case, export_html, export_json, cancel_task,
    save_case_as, stop_playback
};
struct SelectSource { std::string sha256; };
struct SelectStream { int stream_index{}; };
struct Seek { int stream_index{}; std::uint64_t frame{}; };
// One processing plugin of the listening chain.
struct ChainStep {
    PluginRun run;
    bool enabled{true};
    bool operator==(const ChainStep& other) const {
        return enabled == other.enabled && run.plugin_id == other.run.plugin_id && run.parameters == other.run.parameters
            && run.regions == other.run.regions && run.reference == other.run.reference
            && run.band.has_value() == other.run.band.has_value()
            && (!run.band || (run.band->low_hz == other.run.band->low_hz && run.band->high_hz == other.run.band->high_hz));
    }
};

// Listening aids. They change only what is played, never the evidence or the recorded measurements.
struct ListeningOptions {
    bool loop{};
    float speed{1};             // 0.25 to 2; changes the pitch too.
    float gain_db{};            // Applied after the optional normalization, clipped at full scale.
    bool normalize{};           // Peak to -1 dBFS before the gain.
    bool reduce_noise{};
    float noise_reduction{0.7F}; // 0 to 1: strength of the spectral subtraction.
    std::vector<ChainStep> chain; // Processing plugins applied in order before the gain.
    bool operator==(const ListeningOptions&) const = default;
};

struct Audition { AnalysisRequest selection; ListeningOptions listening; }; // Set band for filtered playback.
// Applies the loop and speed of a playback in progress.
struct PlaybackSettings { ListeningOptions listening; };
// Replaces the title, the case information and the report settings of the case.
struct EditCase { std::string title; CaseInformation information; ReportSettings report; };
struct SaveAnnotation { Annotation value; }; // An empty id requests a new host-assigned id.
struct DeleteAnnotation { std::string id; };
// Loads a detailed, unrecorded display of a range. Reply with a new SignalDisplay.
struct ViewRequest { AnalysisRequest selection; };
// Refines the interactive spectrogram with the same FFT settings and a smaller hop.
struct SpectrogramRequest {
    FrameRange frames; // Window start frames to display, inclusive/exclusive.
    std::size_t hop_size{};
};
// Show the host's file dialog for an input, or clear it.
struct ChooseInput { ToolInput input{}; bool clear{}; };
// Runs an analysis plugin and records its result. When reference_recording is set, the host supplies the
// recording chosen for ToolInput::plugin_reference as run.reference.
struct PluginAnalysis { AnalysisRequest selection; PluginRun run; bool reference_recording{}; };
// Runs a processing chain on the selection and records the resulting mono WAV in the case.
struct ExportProcessed { AnalysisRequest selection; std::vector<PluginRun> chain; bool reference_recording{}; };
using Request = std::variant<FileAction, SelectSource, SelectStream, Seek, Audition, AnalysisRequest, SaveAnnotation,
    DeleteAnnotation, ViewRequest, ChooseInput, PlaybackSettings, EditCase, PluginAnalysis, ExportProcessed, SpectrogramRequest>;

struct Progress {
    OperationStage stage{};
    OperationUnit unit{};
    std::uint64_t completed{};
    std::optional<std::uint64_t> total;
    std::string item;

    [[nodiscard]] static Progress snapshot(const OperationProgress& progress);
};

// Prepared display data. A host can exchange this with the render thread as an immutable snapshot.
struct SignalDisplay {
    int sample_rate{};
    FrameRange coverage;
    cyui::Range waveform_grid;
    std::vector<cyui::Peak> waveform;
    SpectralScale spectrum_scale{SpectralScale::amplitude};
    std::vector<cyui::Point> spectrum_db;
    SpectralScale spectrogram_scale{SpectralScale::amplitude};
    std::vector<std::uint64_t> spectrogram_starts;
    std::vector<float> spectrogram_db;
    std::size_t spectrogram_bins{};
    double spectrogram_bin_hz{};
    std::size_t spectrogram_hop{};
    FourierOptions spectrogram_settings;
    std::vector<float> samples; // Optional decoded mono samples, one per frame in coverage.
    std::vector<cyui::Peak> sample_blocks;
};

// Adapts already computed Core measurements. Call when results change, outside the draw loop.
// A slice can omit any of the three measurements. Invalid grids raise ErrorCode::invalid_argument.
[[nodiscard]] SignalDisplay prepare_signal_display(int sample_rate, FrameRange coverage,
    std::span<const WaveformPoint> waveform = {}, const Spectrum* spectrum = nullptr,
    const Spectrogram* spectrogram = nullptr);

// Attach the selected PCM channel or mix to enable sample-level zoom. Prepare off the render thread.
void set_waveform_samples(SignalDisplay& display, std::vector<float> mono);
// Compute a temporary display from the cached samples. Publish it beside its originating display.
[[nodiscard]] SignalDisplay refine_spectrogram(const SignalDisplay& display, const SpectrogramRequest& request);

// Min/max envelope of a complete track, used as a navigator. Peaks are uniform blocks of frames_per_point.
struct SignalOverview {
    int sample_rate{};
    std::uint64_t frames{};
    std::uint64_t frames_per_point{1};
    std::vector<cyui::Peak> peaks;
};

// Incremental builder for SignalOverview, bounded in memory whatever the track length.
class OverviewBuilder {
public:
    explicit OverviewBuilder(int sample_rate, std::size_t budget = 8192);
    void add(std::span<const float> mono);
    [[nodiscard]] SignalOverview finish();

private:
    void flush();
    SignalOverview result_;
    std::size_t budget_;
    std::uint64_t pending_{};
    cyui::Peak current_{};
};

// Marks drawn over the time views: annotations and recorded findings.
enum class MarkerKind { annotation, finding, discontinuity, dtmf, comparison, speech, plugin };
struct Marker {
    MarkerKind kind{};
    FrameRange frames; // begin == end is a point.
    std::string label;
    std::string result_id; // Annotation or recorded result identifier.
};

struct SignalState {
    cyui::WaveformState waveform;
    cyui::PlotState spectrum;
    cyui::PlotState spectrogram;
    bool initialized{};
    FrameRange coverage;   // Display shown by the view ranges above; a new coverage resets them.
    int sample_rate{};
    float legend_width{-1}; // Measured width right of the spectrogram data, to align the views above it.
    bool show_spectrogram{true};
    bool show_spectrum{true};
    bool show_markers{true};
    float spectrogram_floor_db{-100};
    bool log_frequency{};
    // Reference point of the spectrogram measurement (right click): time, frequency and level.
    std::optional<cyui::Point> reference;
    float reference_level{};
    // Time-frequency regions drawn on the spectrogram (Shift+drag, or drag with the region tool).
    bool region_tool{};
    std::vector<TimeFrequencyRegion> regions;
    std::optional<cyui::Point> region_anchor; // Drag in progress: time (s) and frequency (Hz).
    const SignalDisplay* detail_source{}; // Identity only. A new base display invalidates previous requests.
    std::optional<SpectrogramRequest> last_detail_request;
    double detail_after{};
};

// A frequency track drawn over the spectrogram, in track seconds and Hz. NaN marks a gap.
struct TrackOverlay {
    std::string label;
    std::vector<cyui::Point> points;
};

struct SignalInteraction {
    std::optional<std::uint64_t> seek;
    std::optional<FrameRange> selection;
    bool selection_cleared{};
    std::optional<std::size_t> marker; // Index of a clicked marker.
    std::optional<TimeFrequencyRegion> region; // A region the user has just drawn.
    std::optional<SpectrogramRequest> spectrogram_request;
};

// Draws into the current ImGui window. The optional playhead uses decoded frames.
[[nodiscard]] SignalInteraction draw_signal(const char* id, SignalState& state, const SignalDisplay& display,
    std::optional<std::uint64_t> playhead = {}, std::span<const Marker> markers = {},
    std::span<const TrackOverlay> tracks = {}, const SignalDisplay* spectrogram_detail = nullptr,
    bool request_spectrogram_detail = false);

struct ToolInputs {
    std::filesystem::path comparison;
    std::filesystem::path enf_reference;
    std::filesystem::path c2pa_sidecar;
    std::filesystem::path plugin_reference;
    bool model_ready{};
};

struct WorkbenchData {
    std::uint64_t source_revision{}; // Change when replacing the source or switching the active audio stream.
    const SourceFile* source{};
    int stream_index{};
    std::optional<std::uint64_t> frame_count; // Exact decoded length when available.
    std::optional<std::uint64_t> playhead;
    const SignalDisplay* signal{};
    const CaseDocument* document{};
    const CaseReplayReport* replay{};
    bool busy{};
    const Progress* progress{};
    std::string_view error;
    std::span<const Tool> tools{default_tools};
    bool playback_available{};
    // Optional additions used by the full workbench.
    const SignalOverview* overview{};
    const ToolInputs* inputs{};
    bool playing{};
    bool dirty{};
    std::size_t queued{}; // Requests waiting behind the current task.
    std::string_view case_path; // Saved manifest, empty for an unsaved case.
    const PluginRegistry* plugins{}; // Analysis and processing plugins offered by the host.
    const SignalDisplay* spectrogram_detail{};
    bool refine_spectrogram_on_zoom{}; // Host handles SpectrogramRequest and publishes the detail above.
};

enum class Page { overview, signal, results, annotations, integrity };
enum class TimeUnit { seconds, frames };

struct WorkbenchState {
    std::optional<std::uint64_t> source_revision;
    SignalState signal;
    Tool tool{Tool::signal_preview};
    bool use_range{};
    FrameRange frames;
    ChannelSelection channel;
    FourierOptions fourier;
    bool use_band{};
    FrequencyBand band;
    std::optional<Annotation> annotation;
    // Navigation and presentation.
    Page page{Page::overview};
    TimeUnit time_unit{TimeUnit::seconds};
    int inspector_tab{1};
    std::string tool_filter;
    std::string result_filter;
    std::string annotation_filter;
    int result_kind{}; // 0: all kinds.
    std::string selected_result;
    std::string selected_annotation;
    cyui::PlotState result_plot;
    cyui::PlotState result_spectrogram;
    cyui::WaveformState result_waveform;
    std::string result_view; // Result shown in the plot states above.
    bool confirm_delete{};
    ListeningOptions listening;
    bool editing_case{};
    std::string title_draft;
    CaseInformation information_draft;
    // Plugins.
    std::string plugin;                                   // Selected analysis plugin; empty selects state.tool.
    std::map<std::string, PluginParameters> plugin_values; // Values edited per plugin.
    std::optional<FrameRange> noise_sample;               // Passage used by plugins that need a noise sample.
    std::string overlay_result;                           // Plugin result whose tracks are drawn on the spectrogram.
    std::string chain_add;                                // Processor picked in the "Add" list.
};

// Register once during host startup, before drawing contexts concurrently.
void register_translations();

// The complete investigation workspace (page switcher, pages and task banner) for the caller's window.
[[nodiscard]] std::vector<Request> draw_workbench(const char* id, WorkbenchState& state, const WorkbenchData& data);

// One page of the workspace, for hosts with their own navigation. state.page is not used.
[[nodiscard]] std::vector<Request> draw_page(const char* id, Page page, WorkbenchState& state, const WorkbenchData& data);

// Commands and transport for a host's top bar: files, playback, timecode and the running task.
[[nodiscard]] std::vector<Request> draw_command_bar(const char* id, WorkbenchState& state, const WorkbenchData& data);

// Opens the case details editor on the overview page with the current values.
void begin_case_edit(WorkbenchState& state, const CaseDocument& document);

// Requests that hosts can bind to keyboard shortcuts. Empty when not applicable.
[[nodiscard]] std::optional<Request> playback_request(const WorkbenchState& state, const WorkbenchData& data);
[[nodiscard]] std::optional<Request> analysis_request(const WorkbenchState& state, const WorkbenchData& data);

// Navigation labels for hosts that build their own menus. English, translated when drawn.
[[nodiscard]] const char* page_label(Page page) noexcept;
[[nodiscard]] const char* page_icon(Page page) noexcept;
// Number of recorded results in a case.
[[nodiscard]] std::size_t result_count(const CaseDocument& document) noexcept;

// Standalone read-only evidence panels for hosts with their own navigation.
void draw_source(const char* id, const SourceFile& source);
void draw_results(const char* id, const CaseDocument& document);
void draw_replay(const char* id, const CaseReplayReport& replay);

// Formatting shared by the panels and hosts.
[[nodiscard]] std::string format_time(double seconds, bool hours = false);
[[nodiscard]] std::string format_frames_as_time(std::uint64_t frame, int sample_rate);
[[nodiscard]] std::string format_bytes(std::uint64_t bytes);

} // namespace cy::audio::ui
