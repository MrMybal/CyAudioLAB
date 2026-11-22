#pragma once

#include <cy_audio_lab/cy_audio_lab.hpp>
#include <cyui/modules/AudioViews.h>

#include <array>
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

struct AnalysisRequest {
    Tool tool{Tool::signal_preview};
    int stream_index{};
    std::optional<FrameRange> frames; // Empty selects the whole stream.
    ChannelSelection channel;
    FourierOptions fourier;
    std::optional<FrequencyBand> band;
};

enum class FileAction { open_audio, open_case, save_case, replay_case, export_html, export_json, cancel_task };
struct SelectSource { std::string sha256; };
struct SelectStream { int stream_index{}; };
struct Seek { int stream_index{}; std::uint64_t frame{}; };
struct Audition { AnalysisRequest selection; }; // Set band for filtered playback.
struct SaveAnnotation { Annotation value; }; // An empty id requests a new host-assigned id.
using Request = std::variant<FileAction, SelectSource, SelectStream, Seek, Audition, AnalysisRequest, SaveAnnotation>;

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
};

// Adapts already computed Core measurements. Call when results change, outside the draw loop.
// A slice can omit any of the three measurements. Invalid grids raise ErrorCode::invalid_argument.
[[nodiscard]] SignalDisplay prepare_signal_display(int sample_rate, FrameRange coverage,
    std::span<const WaveformPoint> waveform = {}, const Spectrum* spectrum = nullptr,
    const Spectrogram* spectrogram = nullptr);

struct SignalState {
    cyui::WaveformState waveform;
    cyui::PlotState spectrum;
    cyui::PlotState spectrogram;
    bool initialized{};
};

struct SignalInteraction {
    std::optional<std::uint64_t> seek;
    std::optional<FrameRange> selection;
};

// Draws into the current ImGui window. The optional playhead uses decoded frames.
[[nodiscard]] SignalInteraction draw_signal(const char* id, SignalState& state, const SignalDisplay& display,
    std::optional<std::uint64_t> playhead = {});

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
};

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
};

// Register once during host startup, before drawing contexts concurrently.
void register_translations();

// Draws into the caller's window or docking region. Invoke returned requests from the host.
[[nodiscard]] std::vector<Request> draw_workbench(const char* id, WorkbenchState& state, const WorkbenchData& data);

// Standalone read-only evidence panels for hosts with their own navigation.
void draw_source(const char* id, const SourceFile& source);
void draw_results(const char* id, const CaseDocument& document);
void draw_replay(const char* id, const CaseReplayReport& replay);

} // namespace cy::audio::ui
