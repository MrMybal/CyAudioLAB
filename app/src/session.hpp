#pragma once

#include <cy_audio_lab_ui/workbench.hpp>
#include <memory>

namespace cy::audio::desktop {

struct Session {
    std::filesystem::path directory;
    std::filesystem::path manifest;
    CaseDocument document;
    std::optional<std::size_t> active;
    int stream{};
    std::uint64_t revision{};
    std::optional<std::uint64_t> frames;
    std::shared_ptr<const ui::SignalDisplay> signal;
    std::shared_ptr<const ui::SignalOverview> overview; // Whole active track, for navigation.
    std::shared_ptr<const CaseReplayReport> replay;
    bool dirty{};

    [[nodiscard]] const SourceFile* source() const noexcept;
};

struct AnalysisInputs {
    std::filesystem::path comparison;
    std::filesystem::path enf_reference;
    std::filesystem::path c2pa_sidecar;
    std::filesystem::path plugin_reference; // Recording used by plugins that need another recording.
};

struct Playback {
    AudioBuffer audio;
    std::uint64_t begin{};
};

enum class HubState { unchecked, absent, not_ready, ready, unavailable };
struct Catalog {
    HubState hub{};
    std::string detail;
    std::filesystem::path shared_file;
    bool local{};
    bool can_install{};

    [[nodiscard]] bool usable() const noexcept { return local || hub == HubState::ready; }
    [[nodiscard]] ModelStore for_analysis(const ModelStore& store) const;
};

Catalog inspect_models(const ModelStore& store, const OperationControl& control = {});
Catalog install_shared_model(const ModelStore& store, const OperationControl& control = {});
std::string unique_id();
Session empty_session(const std::filesystem::path& data);
void open_audio(Session& session, const std::filesystem::path& path);
void open_case(Session& session, const std::filesystem::path& manifest);
void select_source(Session& session, std::size_t index, std::optional<int> stream = {});
void save_project(Session& session, const std::filesystem::path& manifest);
void export_html(const Session& session, const std::filesystem::path& path);
void export_json(const Session& session, const std::filesystem::path& path);
void save_annotation(Session& session, Annotation annotation);
void delete_annotation(Session& session, std::string_view id);
// Replaces the detailed display with a range of the active track without recording anything in the case.
void load_view(Session& session, const ui::AnalysisRequest& request);
void analyze(Session& session, ui::AnalysisRequest request, const AnalysisInputs& inputs, const ModelStore& models);
// The processing chain of the listening options needs the plugin registry; reference_recording supplies the
// steps that use another recording.
Playback audition(const Session& session, const ui::AnalysisRequest& selection, std::optional<std::uint64_t> from = {},
    const ui::ListeningOptions& listening = {}, const PluginRegistry* plugins = nullptr,
    const std::filesystem::path& reference_recording = {});
// Runs an analysis plugin on the active track and records its result.
void analyze_plugin(Session& session, const ui::PluginAnalysis& request, const AnalysisInputs& inputs, const PluginRegistry& plugins);
// Runs a processing chain on the selection and records the mono WAV it produces.
void export_processed(Session& session, const ui::ExportProcessed& request, const AnalysisInputs& inputs,
    const PluginRegistry& plugins);
// Replaces the title, case information and report settings, and logs the change.
void update_case(Session& session, std::string title, CaseInformation information, ReportSettings report);

} // namespace cy::audio::desktop
