#include <cy_audio_lab_ui/workbench.hpp>

#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {

using namespace cy::audio;
using namespace cy::audio::ui;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Frame {
    explicit Frame(ImVec2 size = {1180, 820}) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(size);
        ImGui::Begin("Test host", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize);
    }
    ~Frame() {
        ImGui::End();
        ImGui::Render();
    }
};

AudioBuffer tone() {
    constexpr int rate = 8000;
    AudioBuffer audio{{}, rate, 1};
    for (int i = 0; i < rate; ++i) {
        const auto phase = 2 * std::numbers::pi * 500 * i / rate;
        audio.interleaved.push_back(static_cast<float>(0.5 * std::sin(phase)));
    }
    return audio;
}

// A plugin of each kind with every parameter type, to draw the plugin panels.
class FakePlugin final : public Plugin {
public:
    explicit FakePlugin(PluginKind kind) {
        descriptor_.id = kind == PluginKind::analyzer ? "test.measure" : "test.isolate";
        descriptor_.version = "1.0.0";
        descriptor_.kind = kind;
        descriptor_.label = kind == PluginKind::analyzer ? "Measure" : "Isolate";
        descriptor_.category = kind == PluginKind::analyzer ? "Measurement" : "Isolation";
        descriptor_.summary = "Test plugin.";
        descriptor_.uses_band = true;
        descriptor_.uses_regions = true;
        descriptor_.reference = kind == PluginKind::analyzer ? PluginReferenceKind::recording : PluginReferenceKind::noise_sample;
        PluginParameter number{"gain", "Gain", "dB", "Level change.", ParameterKind::number, -20, 20, 0, {}, {}};
        PluginParameter frequency{"cutoff", "Cut-off", "Hz", {}, ParameterKind::number, 0, 20000, 1000, {}, {}};
        PluginParameter count{"taps", "Taps", {}, {}, ParameterKind::integer, 1, 64, 8, {}, {}};
        PluginParameter flag{"enabled", "Enabled", {}, {}, ParameterKind::boolean, 0, 1, 1, {}, {}};
        PluginParameter mode{"mode", "Mode", {}, {}, ParameterKind::choice, 0, 1, 0, {{"keep", "Keep"}, {"remove", "Remove"}}, "keep"};
        descriptor_.parameters = {number, frequency, count, flag, mode};
    }
    [[nodiscard]] const PluginDescriptor& descriptor() const noexcept override { return descriptor_; }

private:
    PluginDescriptor descriptor_;
};

SignalDisplay prepare(const AudioBuffer& audio) {
    const FrameRange range{400, 7901};
    const Selection selection{range, {}};
    const FourierOptions fft{256, 128, Window::hann, SpectralScale::amplitude};
    const auto wave = waveform(audio.view(), 500, selection);
    const auto frequency = spectrum(audio.view(), fft, selection);
    const auto time_frequency = spectrogram(audio.view(), fft, selection);
    auto display = prepare_signal_display(audio.sample_rate, range, wave, &frequency, &time_frequency);
    require(display.coverage.begin == 400 && display.coverage.end == 7901, "Display lost the selected range");
    require(display.waveform.size() == wave.size(), "Waveform blocks were lost");
    require(display.waveform_grid.max > static_cast<double>(range.end) / audio.sample_rate, "Wrong grid for short final block");
    require(std::abs(display.spectrum_db.at(15).x - 500) < 0.01, "Wrong frequency axis");
    require(std::abs(display.spectrum_db.at(15).y - 20 * std::log10(0.5)) < 0.02, "Wrong amplitude scale");
    require(display.spectrogram_starts == time_frequency.window_start_frames, "Window positions changed");
    auto broken = time_frequency;
    broken.window_start_frames[1] += 1;
    try {
        static_cast<void>(prepare_signal_display(audio.sample_rate, range, {}, nullptr, &broken));
    } catch (const Error& error) {
        require(error.code() == ErrorCode::invalid_argument, "Wrong malformed grid error");
        return display;
    }
    throw std::runtime_error("Malformed grid accepted");
}

void render_panels(const SignalDisplay& display) {
    SourceFile source;
    source.path = "fixture.wav";
    source.sha256 = std::string(64, 'a');
    source.byte_size = 16044;
    source.media.container = "wav";
    source.media.audio_tracks.push_back({.stream_index = 2, .codec = "pcm_s16le", .sample_rate = 8000, .channels = 1});
    CaseDocument document;
    document.sources.push_back(source);
    document.annotations.push_back({.id = "point", .source_sha256 = source.sha256, .stream_index = 2,
        .frames = {500, 501}, .label = "Reference", .note = "Saved annotation"});
    document.channel_stats.push_back({.id = "levels"});
    RecordedPluginAnalysis plugin_record;
    plugin_record.id = "measured";
    plugin_record.plugin_id = "test.measure";
    plugin_record.plugin_label = "Measure";
    plugin_record.plugin_version = "1.0.0";
    plugin_record.slice = {source.sha256, 2, {400, 7000}, {}};
    plugin_record.analyzer = {"plugin:test.measure", 1, "test", "test"};
    plugin_record.result.summary = "Two events found.";
    plugin_record.result.metrics = {{"peak_hz", "Peak frequency", "Hz", 500, 0}, {"level", "Level", "dBFS", -6, 0}};
    plugin_record.result.events = {{"impulse", "Impulse", {1000, 1200}, FrequencyBand{100, 900}, std::nullopt, -3, EventSeverity::warning, "Peak -3 dBFS"},
        {"repeat", "Repeated passage", {5000, 6000}, std::nullopt, FrameRange{1000, 2000}, 0.95, EventSeverity::notice, {}}};
    plugin_record.result.series = {{"f0", "Pitch", "s", "Hz", SeriesDisplay::track, {0.1, 0.2, 0.3}, {120, std::nan(""), 130}, 0},
        {"level", "Level", "s", "dBFS", SeriesDisplay::line, {0.1, 0.2, 0.3}, {-20, -10, -15}, 0},
        {"grid", "Grid score", "samples", "", SeriesDisplay::bars, {0, 1, 2}, {1, 5, 2}, 0}};
    plugin_record.result.tables = {{"structure", "Structure", {"Offset", "Size"}, {{"0", "44"}, {"44", "16000"}}}};
    plugin_record.result.notes = {"Indicative only."};
    document.plugin_analyses.push_back(plugin_record);
    RecordedProcessedExcerpt processed;
    processed.id = "isolated";
    processed.slice = {source.sha256, 2, {400, 7000}, {}};
    processed.chain = {{"test.isolate", "Isolate", "1.0.0", std::nullopt, {}, std::nullopt, {}, std::nullopt}};
    processed.analyzer = {"processed_excerpt", 1, "test", "test"};
    processed.relative_path = "processed.wav";
    processed.sha256 = std::string(64, 'c');
    processed.sample_rate = 8000;
    processed.frames = 6600;
    document.processed_excerpts.push_back(processed);
    PluginRegistry plugins;
    plugins.add(std::make_shared<FakePlugin>(PluginKind::analyzer));
    plugins.add(std::make_shared<FakePlugin>(PluginKind::processor));
    CaseReplayReport replay;
    replay.files.push_back({CaseFileKind::source, source.sha256, source.path, source.sha256, std::string(64, 'b'),
        CaseFileStatus::mismatch, "Changed fixture"});
    replay.analyses.push_back({"levels", "channel_stats", ReplayInput::source, CaseReplayStatus::mismatch,
        {}, {}, {{"rms", "0.4", "0.3", 1e-10}}});
    std::string detail = "levels";
    auto progress = Progress::snapshot({OperationStage::replaying_analyses, OperationUnit::items, 1, 3, detail});
    detail.clear();
    require(progress.item == "levels", "Progress must own the item string");
    const WorkbenchData data{.source_revision = 1, .source = &source, .stream_index = 2,
        .frame_count = 8000, .playhead = 4300, .signal = &display, .document = &document,
        .replay = &replay, .busy = true, .progress = &progress, .plugins = &plugins};
    WorkbenchState a;
    WorkbenchState b;
    for (const auto* theme : {"mid-grey", "light-grey", "amber-night", "violet", "navy"}) {
        cyui::Config config;
        config.themeKey = theme;
        cyui::apply(config);
        for (const auto* locale : {"en", "fr"}) {
            require(cyui::setLocale(locale), "Could not select locale");
            {
                const Frame frame;
                require(draw_workbench("panel-a", a, data).empty(), "Idle rendering emitted an action");
                draw_source("summary", source);
                draw_results("results", document);
                draw_replay("audit", replay);
            }
            for (const auto page : {Page::overview, Page::signal, Page::results, Page::annotations, Page::integrity}) {
                const Frame frame;
                a.annotation = document.annotations[0];
                a.editing_case = page == Page::overview;
                a.signal.log_frequency = page == Page::signal;
                a.listening.reduce_noise = true;
                a.plugin = page == Page::signal ? "test.measure" : "";
                a.signal.regions = {{{1000, 3000}, {200, 1500}}};
                a.noise_sample = FrameRange{100, 300};
                a.overlay_result = "measured";
                a.selected_result = page == Page::results ? "measured" : "levels";
                if (a.listening.chain.empty()) a.listening.chain.push_back({{"test.isolate", {}, {}, {}, {}}, true});
                for (int tab = 0; tab < 3; ++tab) {
                    a.inspector_tab = tab;
                    require(draw_page("page", page, a, data).empty(), "Page rendering emitted an action");
                }
                require(draw_command_bar("commands", a, data).empty(), "Command bar emitted an action");
            }
            a.annotation.reset();
            {
                const Frame frame({600, 700});
                require(draw_workbench("panel-b", b, data).empty(), "Second panel emitted an action");
            }
            require(ImGui::GetDrawData()->TotalVtxCount > 100, "UI did not produce draw commands");
        }
    }
    require(cyui::tr("CyAudioLab.Open audio", "Open audio") == "Ouvrir un fichier audio", "French catalog was not registered");
    require(a.source_revision == 1 && b.source_revision == 1 && a.frames.end == 8000, "Panel state was not initialized");
    auto changed = data;
    changed.source_revision = 2;
    {
        const Frame frame;
        a.use_range = true;
        a.annotation = document.annotations[0];
        static_cast<void>(draw_workbench("panel-a", a, changed));
    }
    require(!a.use_range && !a.annotation && b.source_revision == 1, "Source replacement leaked across panel states");
}

void host_requests() {
    require(cyui::setLocale("en"), "Could not restore English locale");
    const WorkbenchData data{.busy = true};
    WorkbenchState state;
    ImVec2 cancel;
    {
        const Frame frame;
        // The running task leads the workbench so that it stays reachable: measure its button in the current theme.
        cyui::button("Cancel task");
        const auto min = ImGui::GetItemRectMin();
        const auto max = ImGui::GetItemRectMax();
        cancel = {(min.x + max.x) / 2, (min.y + max.y) / 2};
    }
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(cancel.x, cancel.y);
    {
        const Frame frame;
        require(draw_workbench("commands", state, data).empty(), "Hover emitted an action");
    }
    io.AddMouseButtonEvent(0, true);
    {
        const Frame frame;
        require(draw_workbench("commands", state, data).empty(), "Mouse down emitted an action");
    }
    io.AddMouseButtonEvent(0, false);
    {
        const Frame frame;
        const auto requests = draw_workbench("commands", state, data);
        require(requests.size() == 1 && std::get_if<FileAction>(&requests.front()) &&
            std::get<FileAction>(requests.front()) == FileAction::cancel_task, "Cancel button did not emit exactly one host request");
    }
}

void gesture(SignalDisplay display) {
    display.spectrum_db.clear();
    display.spectrogram_starts.clear();
    SignalState state;
    ImVec2 start;
    {
        const Frame frame;
        start = ImGui::GetCursorScreenPos();
        static_cast<void>(draw_signal("interaction", state, display));
    }
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(start.x + 220, start.y + 65);
    io.AddMouseButtonEvent(0, true);
    {
        const Frame frame;
        const auto result = draw_signal("interaction", state, display);
        require(result.seek && *result.seek >= display.coverage.begin && *result.seek < display.coverage.end,
            "Waveform click did not emit a frame-based seek");
    }
    io.AddMousePosEvent(start.x + 480, start.y + 65);
    {
        const Frame frame;
        const auto result = draw_signal("interaction", state, display);
        require(result.selection && result.selection->begin < result.selection->end
            && result.selection->end <= display.coverage.end, "Waveform drag did not emit a frame range");
    }
    io.AddMouseButtonEvent(0, false);
    {
        const Frame frame;
        static_cast<void>(draw_signal("interaction", state, display));
    }
}

void zoom(SignalDisplay display, const AudioBuffer& audio) {
    set_waveform_samples(display, {audio.interleaved.begin() + display.coverage.begin, audio.interleaved.begin() + display.coverage.end});
    SignalState state;
    {
        const Frame frame;
        require(!draw_signal("zoom", state, display).spectrogram_request,
            "Signal widget requested background work from an inactive host");
    }
    state.waveform.view = {1'000.0 / audio.sample_rate, 1'200.0 / audio.sample_rate};
    std::optional<SpectrogramRequest> request;
    {
        const Frame frame;
        request = draw_signal("zoom", state, display, {}, {}, {}, nullptr, true).spectrogram_request;
    }
    require(request && request->hop_size == 1 && request->frames.begin <= 1000 && request->frames.end >= 1200,
        "Close zoom did not request the visible frames at a finer hop");
    const auto detail = refine_spectrogram(display, *request);
    {
        const Frame frame;
        require(!draw_signal("zoom", state, display, {}, {}, {}, &detail, true).spectrogram_request,
            "Render requested a refinement it already has");
        require(state.waveform.view.min == 1'000.0 / audio.sample_rate && state.waveform.view.max == 1'200.0 / audio.sample_rate,
            "Refinement reset the waveform zoom");
    }
}

} // namespace

int main() {
    IMGUI_CHECKVERSION();
    auto* context = ImGui::CreateContext();
    try {
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().DisplaySize = {1200, 840};
        unsigned char* pixels = nullptr;
        int width = 0;
        int height = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        register_translations();
        const auto audio = tone();
        const auto signal = prepare(audio);
        render_panels(signal);
        gesture(signal);
        host_requests();
        zoom(signal, audio);
        std::cout << "Embedded panels, five themes, two locales and timeline gestures verified\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        ImGui::DestroyContext(context);
        return 1;
    }
    ImGui::DestroyContext(context);
}
