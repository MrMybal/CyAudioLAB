#include "panels.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace cy::audio::ui {
namespace {

using detail::label;
using detail::tr;

constexpr std::uint64_t maximum_frame = std::numeric_limits<std::uint64_t>::max() / 2;

const AudioTrack* active_track(const WorkbenchData& data) {
    return data.source ? detail::find_track(*data.source, data.stream_index) : nullptr;
}

bool band_valid(const FrequencyBand& band, int sample_rate) {
    return std::isfinite(band.low_hz) && std::isfinite(band.high_hz)
        && band.low_hz >= 0 && band.high_hz > band.low_hz && band.high_hz <= sample_rate / 2.0;
}

bool fft_valid(const FourierOptions& fourier) {
    return fourier.window_size >= 8 && fourier.window_size <= (1U << 20) && std::has_single_bit(fourier.window_size)
        && fourier.hop_size > 0 && fourier.hop_size <= fourier.window_size;
}

bool available(const WorkbenchData& data, Tool tool) {
    return std::ranges::find(data.tools, tool) != data.tools.end();
}

std::uint64_t track_end(const WorkbenchData& data) {
    return data.frame_count.value_or(data.overview ? data.overview->frames : data.signal ? data.signal->coverage.end : 0);
}

void synchronize(WorkbenchState& state, const WorkbenchData& data, const AudioTrack* track) {
    const auto end = track_end(data);
    if (state.source_revision == data.source_revision) {
        if (!state.frames.end && !state.use_range) state.frames.end = end;
        return;
    }
    const bool first_source = !state.source_revision || state.page == Page::overview;
    state.source_revision = data.source_revision;
    state.frames = {0, end};
    state.use_range = false;
    state.use_band = false;
    state.band = {0, track && track->sample_rate > 0 ? track->sample_rate / 2.0 : 0.0};
    state.channel = {};
    state.signal = {};
    state.annotation.reset();
    state.confirm_delete = false;
    if (track && first_source && state.page == Page::overview) state.page = Page::signal;
}

struct Check {
    bool ok{true};
    std::string message;
    cyui::Tone tone{cyui::Tone::warning};
};

std::optional<FrameRange> tool_frames(const WorkbenchState& state, const ToolInfo& info) {
    if (!state.use_range || info.scope == ToolScope::whole_file) return std::nullopt;
    if (info.scope == ToolScope::from_start) return FrameRange{0, state.frames.end};
    return state.frames;
}

bool tool_band(const WorkbenchState& state, const ToolInfo& info) {
    return info.requires_band || (info.uses_band && state.use_band);
}

Check validate(const WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, const ToolInfo& info) {
    if (!available(data, info.tool)) return {false, tr("This tool is unavailable in this build.")};
    if (state.use_range && info.scope != ToolScope::whole_file) {
        const auto begin = info.scope == ToolScope::from_start ? 0 : state.frames.begin;
        if (begin >= state.frames.end) return {false, tr("The selection is empty. Drag on the waveform or enter a range.")};
        if (data.frame_count && state.frames.end > *data.frame_count) return {false, tr("The selection ends after the end of the track.")};
    }
    if (info.uses_channel && state.channel.mode == ChannelMode::difference && state.channel.channel == state.channel.other_channel) {
        return {false, tr("Choose two different channels for the difference.")};
    }
    if (info.uses_fft && !fft_valid(state.fourier)) return {false, tr("The FFT size must be a power of two and the hop must not exceed it.")};
    if (tool_band(state, info) && !band_valid(state.band, track.sample_rate)) {
        return {false, tr("The frequency band must lie between 0 Hz and the Nyquist frequency.")};
    }
    if (info.tool == Tool::synthetic_speech && data.inputs && !data.inputs->model_ready) {
        return {false, tr("Install the AASIST model in Settings before running this tool.")};
    }
    if (info.input && info.input_required && data.inputs) {
        const auto& inputs = *data.inputs;
        const bool missing = *info.input == ToolInput::comparison ? inputs.comparison.empty()
            : *info.input == ToolInput::enf_reference ? inputs.enf_reference.empty() : inputs.c2pa_sidecar.empty();
        if (missing) return {true, tr("You will be asked to choose the required file when you run the tool."), cyui::Tone::info};
    }
    return {};
}

AnalysisRequest build_request(const WorkbenchState& state, const AudioTrack& track, const ToolInfo& info) {
    AnalysisRequest request{info.tool, track.stream_index, tool_frames(state, info), state.channel, state.fourier,
        tool_band(state, info) ? std::optional{state.band} : std::nullopt};
    if (info.tool == Tool::welch) request.fourier.scale = SpectralScale::power_density;
    return request;
}

std::optional<FrameRange> selection(const WorkbenchState& state) {
    return state.use_range && state.frames.end > state.frames.begin ? std::optional{state.frames} : std::nullopt;
}

// ---------------------------------------------------------------- Shared editors

int rate_of(const WorkbenchData& data, const AudioTrack* track) {
    if (track && track->sample_rate > 0) return track->sample_rate;
    return data.signal ? data.signal->sample_rate : 0;
}

bool edit_frame(const char* id, std::uint64_t& frame, int rate, TimeUnit unit, std::uint64_t limit) {
    bool changed = false;
    ImGui::SetNextItemWidth(-1);
    if (unit == TimeUnit::seconds && rate > 0) {
        double value = static_cast<double>(frame) / rate;
        if (ImGui::InputDouble(id, &value, 0, 0, "%.3f s")) {
            value = std::max(0.0, value);
            frame = std::min<std::uint64_t>(limit, static_cast<std::uint64_t>(std::llround(value * rate)));
            changed = true;
        }
    } else {
        std::uint64_t value = frame;
        if (ImGui::InputScalar(id, ImGuiDataType_U64, &value)) {
            frame = std::min(value, limit);
            changed = true;
        }
    }
    return changed;
}

// Start, end and duration rows inside an open property table.
bool edit_range(FrameRange& frames, int rate, TimeUnit unit, std::uint64_t limit, bool point_allowed = false) {
    bool changed = false;
    cyui::property(tr("Start").c_str());
    changed |= edit_frame("##range-start", frames.begin, rate, unit, limit);
    cyui::property(tr("End").c_str(), tr("The end is exclusive: the last selected frame is the one before it.").c_str());
    changed |= edit_frame("##range-end", frames.end, rate, unit, limit);
    cyui::property(tr("Duration").c_str());
    if (frames.end >= frames.begin) {
        const auto length = frames.end - frames.begin;
        const auto text = rate > 0 ? detail::fixed(static_cast<double>(length) / rate, 3) + " s  ·  " + std::to_string(length) + " " + tr("frames")
                                   : std::to_string(length) + " " + tr("frames");
        if (length == 0 && point_allowed) cyui::textDim("%s", tr("Point").c_str());
        else cyui::textDim("%s", text.c_str());
    } else {
        cyui::textColoured(cyui::palette().error, "%s", tr("The end precedes the start.").c_str());
    }
    return changed;
}

void edit_channel(ChannelSelection& selection, int channels) {
    const char* modes[]{"Single channel", "Mix to mono", "Channel difference"};
    auto mode = static_cast<std::size_t>(selection.mode);
    if (mode >= std::size(modes) || (mode == 2 && channels < 2)) mode = 0;
    selection.mode = static_cast<ChannelMode>(mode);
    cyui::property(tr("Channels").c_str(), tr("Analyse one channel, the mono mix, or the difference of two channels (useful to reveal edits in stereo recordings).").c_str());
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##channel-mode", tr(modes[mode]).c_str())) {
        for (std::size_t i = 0; i < (channels > 1 ? std::size(modes) : 2); ++i) {
            if (ImGui::Selectable(label(modes[i]).c_str(), mode == i)) selection.mode = static_cast<ChannelMode>(i);
        }
        ImGui::EndCombo();
    }
    if (selection.mode == ChannelMode::average || channels < 1) return;
    const auto channel_combo = [channels](const char* id, int& value) {
        value = std::clamp(value, 0, channels - 1);
        const auto current = tr("Channel") + " " + std::to_string(value + 1);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo(id, current.c_str())) {
            for (int i = 0; i < channels; ++i) {
                const auto text = tr("Channel") + " " + std::to_string(i + 1) + "###" + std::to_string(i);
                if (ImGui::Selectable(text.c_str(), value == i)) value = i;
            }
            ImGui::EndCombo();
        }
    };
    cyui::property(tr("Channel").c_str());
    channel_combo("##channel", selection.channel);
    if (selection.mode == ChannelMode::difference) {
        cyui::property(tr("Subtract channel").c_str());
        channel_combo("##subtract-channel", selection.other_channel);
    }
}

void edit_band(FrequencyBand& band, int rate) {
    struct Preset { const char* name; double low; double high; };
    constexpr Preset presets[]{{"Full band", 0, 0}, {"Telephone speech (300–3400 Hz)", 300, 3400},
        {"Speech intelligibility (500–4000 Hz)", 500, 4000}, {"Mains hum (40–70 Hz)", 40, 70},
        {"Low rumble (20–150 Hz)", 20, 150}, {"High frequencies (above 4 kHz)", 4000, 0},
        {"Remove rumble (high-pass 150 Hz)", 150, 0}, {"Remove hiss (low-pass 4 kHz)", 0, 4000}};
    const auto nyquist = rate / 2.0;
    cyui::property(tr("Preset").c_str());
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##band-preset", tr("Choose…").c_str())) {
        for (const auto& preset : presets) {
            const auto high = preset.high > 0 ? std::min(preset.high, nyquist) : nyquist;
            if (preset.low >= high) continue;
            if (ImGui::Selectable(label(preset.name).c_str())) band = {preset.low, high};
        }
        ImGui::EndCombo();
    }
    cyui::property(tr("Low frequency (Hz)").c_str());
    ImGui::SetNextItemWidth(-1);
    ImGui::InputDouble("##low-hz", &band.low_hz, 0, 0, "%.1f Hz");
    cyui::property(tr("High frequency (Hz)").c_str());
    ImGui::SetNextItemWidth(-1);
    ImGui::InputDouble("##high-hz", &band.high_hz, 0, 0, "%.1f Hz");
    if (!band_valid(band, rate)) {
        cyui::property("");
        cyui::textColoured(cyui::palette().error, "%s 0 – %s", tr("Allowed:").c_str(), detail::hz(nyquist).c_str());
    }
}

void edit_fourier(FourierOptions& fourier, int rate) {
    constexpr std::size_t sizes[]{256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536};
    cyui::property(tr("FFT size").c_str(), tr("Larger windows separate close frequencies better but blur fast changes in time.").c_str());
    ImGui::SetNextItemWidth(-1);
    const auto current = std::to_string(fourier.window_size);
    if (ImGui::BeginCombo("##fft-size", current.c_str())) {
        for (const auto size : sizes) {
            if (ImGui::Selectable(std::to_string(size).c_str(), size == fourier.window_size)) {
                const auto divisor = fourier.hop_size ? std::max<std::size_t>(1, fourier.window_size / fourier.hop_size) : 4;
                fourier.window_size = size;
                fourier.hop_size = std::max<std::size_t>(1, size / divisor);
            }
        }
        ImGui::EndCombo();
    }
    constexpr std::pair<std::size_t, const char*> overlaps[]{{1, "None"}, {2, "50 %"}, {4, "75 %"}, {8, "87.5 %"}};
    cyui::property(tr("Overlap").c_str(), tr("Overlapping windows give a smoother spectrogram and more stable averages, at a higher cost.").c_str());
    std::string overlap = tr("Hop") + " " + std::to_string(fourier.hop_size);
    for (const auto& [divisor, name] : overlaps) {
        if (fourier.window_size / divisor == fourier.hop_size && fourier.window_size % divisor == 0) overlap = tr(name);
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##fft-overlap", overlap.c_str())) {
        for (const auto& [divisor, name] : overlaps) {
            if (ImGui::Selectable(label(name).c_str(), fourier.window_size / divisor == fourier.hop_size)) {
                fourier.hop_size = std::max<std::size_t>(1, fourier.window_size / divisor);
            }
        }
        ImGui::EndCombo();
    }
    constexpr std::array windows{"Rectangular", "Hann", "Hamming", "Blackman"};
    const auto window = static_cast<std::size_t>(fourier.window);
    cyui::property(tr("Window").c_str());
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##fft-window", tr(window < windows.size() ? windows[window] : "Unavailable").c_str())) {
        for (std::size_t i = 0; i < windows.size(); ++i) {
            if (ImGui::Selectable(label(windows[i]).c_str(), i == window)) fourier.window = static_cast<Window>(i);
        }
        ImGui::EndCombo();
    }
    if (rate > 0 && fourier.window_size) {
        cyui::property(tr("Resolution").c_str());
        const auto text = detail::hz(static_cast<double>(rate) / fourier.window_size) + "  ·  "
            + detail::fixed(1000.0 * fourier.hop_size / rate, 1) + " ms";
        cyui::textDim("%s", text.c_str());
    }
}

void time_unit_switch(WorkbenchState& state) {
    const std::string seconds = tr("Time");
    const std::string frames = tr("Frames");
    const char* units[]{seconds.c_str(), frames.c_str()};
    int unit = static_cast<int>(state.time_unit);
    if (cyui::segmented("##time-unit", units, 2, &unit, -1)) state.time_unit = static_cast<TimeUnit>(unit);
}

// ---------------------------------------------------------------- Command bar

void case_menu_items(const WorkbenchData& data, std::vector<Request>& requests) {
    const auto item = [&](const char* text, const char* shortcut, FileAction action, bool enabled) {
        if (ImGui::MenuItem(label(text).c_str(), shortcut, false, enabled)) requests.emplace_back(action);
    };
    item("Open audio…", "Ctrl+O", FileAction::open_audio, !data.busy);
    item("Open case…", "Ctrl+Shift+O", FileAction::open_case, !data.busy);
    ImGui::Separator();
    item("Save case", "Ctrl+S", FileAction::save_case, data.document && !data.busy);
    item("Save case as…", "Ctrl+Shift+S", FileAction::save_case_as, data.document && !data.busy);
    ImGui::Separator();
    item("Verify the case (replay)", "F5", FileAction::replay_case, data.document && !data.busy);
    item("Export HTML report…", nullptr, FileAction::export_html, data.document && !data.busy);
    item("Export replay JSON…", nullptr, FileAction::export_json, data.replay && !data.busy);
    if (data.document && data.document->sources.size() > 1 && ImGui::BeginMenu(label("Active source").c_str(), !data.busy)) {
        for (const auto& source : data.document->sources) {
            const cyui::ScopedID source_id(source.sha256.c_str());
            const bool selected = data.source && data.source->sha256 == source.sha256;
            if (ImGui::MenuItem(detail::path_text(source.path.filename()).c_str(), nullptr, selected) && !selected) {
                requests.emplace_back(SelectSource{source.sha256});
            }
        }
        ImGui::EndMenu();
    }
}

void task_status(const WorkbenchData& data, std::vector<Request>& requests, bool cancel_first) {
    if (!data.busy) return;
    if (cancel_first) {
        if (cyui::button(label("Cancel task").c_str())) requests.emplace_back(FileAction::cancel_task);
        ImGui::SameLine();
    }
    cyui::spinner("##busy", 6);
    ImGui::SameLine();
    const auto stage = detail::stage_text(data.progress);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(stage.c_str());
    ImGui::SameLine();
    const auto count = detail::progress_count(data.progress);
    const auto width = cancel_first ? std::max(cyui::dp(120), ImGui::GetContentRegionAvail().x) : cyui::dp(170);
    cyui::progressBar(detail::progress_fraction(data.progress), {width, ImGui::GetFrameHeight() * 0.7F},
        count.empty() ? nullptr : count.c_str());
    if (data.progress && !data.progress->item.empty()) cyui::tooltip(data.progress->item.c_str());
    if (data.queued) {
        ImGui::SameLine();
        const auto text = "+" + std::to_string(data.queued) + " " + tr("queued");
        cyui::badge(text.c_str(), cyui::Tone::info);
    }
    if (!cancel_first) {
        ImGui::SameLine();
        if (cyui::iconButton(cyui::icon::close, tr("Cancel task (Esc)").c_str())) requests.emplace_back(FileAction::cancel_task);
    }
}

void command_bar(WorkbenchState& state, const WorkbenchData& data, std::vector<Request>& requests, bool task) {
    const auto* track = active_track(data);
    {
        const cyui::ScopedDisabled disabled(data.busy);
        if (cyui::iconButton(cyui::icon::openFile, tr("Open audio (Ctrl+O)").c_str())) requests.emplace_back(FileAction::open_audio);
        ImGui::SameLine(0, cyui::dp(2));
        if (cyui::iconButton(cyui::icon::folder, tr("Open case (Ctrl+Shift+O)").c_str())) requests.emplace_back(FileAction::open_case);
        ImGui::SameLine(0, cyui::dp(2));
        const cyui::ScopedDisabled no_case(!data.document);
        const auto save_tip = tr(data.dirty ? "Save case (Ctrl+S) — unsaved changes" : "Save case (Ctrl+S)");
        if (cyui::iconButton(cyui::icon::save, save_tip.c_str(), data.dirty, cyui::palette().warning)) {
            requests.emplace_back(FileAction::save_case);
        }
    }
    ImGui::SameLine(0, cyui::dp(2));
    if (cyui::iconButton(cyui::icon::more, tr("Case actions").c_str())) ImGui::OpenPopup("##case-actions");
    if (ImGui::BeginPopup("##case-actions")) {
        case_menu_items(data, requests);
        ImGui::EndPopup();
    }
    cyui::toolbarSeparator();
    {
        const bool can_play = data.playback_available && track && !data.busy;
        const cyui::ScopedDisabled disabled(!can_play && !data.playing);
        if (data.playing) {
            if (cyui::iconButton(cyui::icon::stop, tr("Stop (Space)").c_str(), true)) requests.emplace_back(FileAction::stop_playback);
        } else if (cyui::iconButton(cyui::icon::play, tr(state.use_range ? "Play the selection (Space)" : "Play from the cursor (Space)").c_str())) {
            if (auto request = playback_request(state, data)) requests.push_back(std::move(*request));
        }
        ImGui::SameLine(0, cyui::dp(2));
        const auto band_tip = tr("Band listening: play only the chosen frequency band");
        if (cyui::iconButton(cyui::icon::headphone, band_tip.c_str(), state.use_band)) state.use_band = !state.use_band;
        ImGui::SameLine(0, cyui::dp(2));
        if (cyui::iconButton(cyui::icon::loop, tr("Repeat the passage").c_str(), state.listening.loop)) {
            state.listening.loop = !state.listening.loop;
            if (data.playing) requests.emplace_back(PlaybackSettings{state.listening});
        }
        ImGui::SameLine(0, cyui::dp(2));
        if (cyui::iconButton(cyui::icon::previous, tr("Cursor to start (Home)").c_str()) && track) {
            requests.emplace_back(Seek{track->stream_index, state.use_range ? state.frames.begin : 0});
        }
    }
    cyui::toolbarSeparator();
    const auto rate = rate_of(data, track);
    {
        const cyui::ScopedFont mono(cyui::monoFont(), 1.1F);
        ImGui::AlignTextToFramePadding();
        const auto cursor = rate > 0 ? format_time(static_cast<double>(data.playhead.value_or(0)) / rate, true) : std::string("--:--:--.---");
        ImGui::TextUnformatted(cursor.c_str());
    }
    cyui::tooltip(tr("Cursor position").c_str());
    if (state.listening.speed != 1.0F) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        cyui::badge((detail::fixed(state.listening.speed, 2) + "x").c_str(), cyui::Tone::info);
        cyui::tooltip(tr("Playback speed").c_str());
    }
    if (const auto range = selection(state); range && rate > 0) {
        ImGui::SameLine(0, cyui::dp(12));
        ImGui::AlignTextToFramePadding();
        const auto text = detail::range_text(*range, rate) + "  (" + detail::fixed(static_cast<double>(range->end - range->begin) / rate, 3) + " s)";
        cyui::textDim("%s", text.c_str());
        cyui::tooltip(tr("Selection").c_str());
    }
    if (task && data.busy) {
        ImGui::SameLine(0, cyui::dp(18));
        task_status(data, requests, false);
    } else if (!data.busy && data.document) {
        ImGui::SameLine(0, cyui::dp(18));
        ImGui::AlignTextToFramePadding();
        if (data.dirty) cyui::badge(tr("Unsaved changes").c_str(), cyui::Tone::warning);
        else if (!data.case_path.empty()) cyui::badge(tr("Saved").c_str(), cyui::Tone::success);
        if (data.replay) {
            ImGui::SameLine();
            cyui::badge(tr(data.replay->matches_recorded ? "Verified" : "Verification failed").c_str(),
                data.replay->matches_recorded ? cyui::Tone::success : cyui::Tone::error);
        }
    }
}

// ---------------------------------------------------------------- Overview page

void case_card(WorkbenchState& state, const WorkbenchData& data);
void case_editor(WorkbenchState& state, const WorkbenchData& data, std::vector<Request>& requests);
void points_card(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests);

void step_card(const char* id, const char* icon, const char* title, const char* text) {
    if (cyui::beginCard(id, nullptr, 118)) {
        if (cyui::iconsAvailable()) {
            const cyui::ScopedFont big(nullptr, 1.5F);
            cyui::textColoured(cyui::palette().accent, "%s", icon);
        }
        cyui::heading(tr(title).c_str(), 3);
        ImGui::PushTextWrapPos(0);
        cyui::textDim("%s", tr(text).c_str());
        ImGui::PopTextWrapPos();
    }
    cyui::endCard();
}

void welcome(std::vector<Request>& requests, const WorkbenchData& data) {
    cyui::space(18);
    cyui::heading(tr("Start an investigation").c_str(), 1);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cyui::dp(720));
    cyui::textDim("%s", tr("Open an audio or video file to examine it. Every analysis you run is recorded with its parameters "
        "in a case that you can save, verify again later and export as a report.").c_str());
    ImGui::PopTextWrapPos();
    cyui::space(10);
    {
        const cyui::ScopedDisabled disabled(data.busy);
        if (cyui::iconTextButton(cyui::icon::openFile, label("Open audio file").c_str(), cyui::Variant::primary)) {
            requests.emplace_back(FileAction::open_audio);
        }
        ImGui::SameLine();
        if (cyui::iconTextButton(cyui::icon::folder, label("Open a saved case").c_str())) requests.emplace_back(FileAction::open_case);
    }
    cyui::textFaint("%s", tr("You can also drop a file on the window.").c_str());
    cyui::space(16);
    if (ImGui::BeginTable("##steps", 3, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        step_card("##step-1", cyui::icon::importFile, "1. Collect", "Open the evidence. CyAudioLab computes its SHA-256 and never modifies it.");
        ImGui::TableNextColumn();
        step_card("##step-2", cyui::icon::search, "2. Examine", "Navigate the waveform and spectrogram, select passages, listen to them and run analyses.");
        ImGui::TableNextColumn();
        step_card("##step-3", cyui::icon::document, "3. Report", "Annotate findings, save the case, verify that every result can be reproduced and export a report.");
        ImGui::EndTable();
    }
}

void kpi(const char* id, const char* title, const std::string& value, const char* caption, cyui::Tone tone, Page target,
    WorkbenchState& state) {
    if (cyui::beginCard(id, nullptr, 82)) {
        cyui::overline(tr(title).c_str());
        {
            const cyui::ScopedFont big(cyui::boldFont(), 1.6F);
            if (tone == cyui::Tone::neutral) ImGui::TextUnformatted(value.c_str());
            else cyui::textColoured(cyui::toneColour(tone), "%s", value.c_str());
        }
        cyui::textFaint("%s", tr(caption).c_str());
    }
    cyui::endCard();
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (ImGui::IsItemClicked()) state.page = target;
}

std::vector<Request> quick_triage(const WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track) {
    std::vector<Request> requests;
    for (const auto tool : {Tool::container_encoding, Tool::channel_stats, Tool::anomalies, Tool::discontinuities, Tool::c2pa}) {
        if (!available(data, tool)) continue;
        auto request = build_request(state, track, tool_info(tool));
        request.frames.reset();
        request.band.reset();
        request.channel = {};
        requests.emplace_back(request);
    }
    return requests;
}

void checklist_item(bool done, const char* text, const char* action, const std::function<void()>& run) {
    const cyui::ScopedID id(text);
    const auto& p = cyui::palette();
    ImGui::AlignTextToFramePadding();
    if (cyui::iconsAvailable()) cyui::textColoured(done ? p.success : p.textFaint, "%s", done ? cyui::icon::check : cyui::icon::statusCircle);
    else cyui::textColoured(done ? p.success : p.textFaint, "%s", done ? "[x]" : "[ ]");
    ImGui::SameLine();
    if (done) cyui::textDim("%s", tr(text).c_str());
    else ImGui::TextUnformatted(tr(text).c_str());
    if (action && !done) {
        ImGui::SameLine();
        if (cyui::linkText(label(action).c_str())) run();
    }
}

void overview_page(WorkbenchState& state, const WorkbenchData& data, std::vector<Request>& requests) {
    const auto* track = active_track(data);
    const bool has_sources = data.document && !data.document->sources.empty();
    if (!data.source && !has_sources) {
        welcome(requests, data);
        return;
    }
    const auto& document = *data.document;
    const auto title = !document.title.empty() ? document.title
        : data.source ? detail::path_text(data.source->path.filename()) : tr("Investigation");
    cyui::heading(title.c_str(), 1);
    if (data.case_path.empty()) cyui::textDim("%s", tr("Unsaved case — save it to keep the results and annotations.").c_str());
    else cyui::textDim("%s", std::string(data.case_path).c_str());
    cyui::space(6);

    const auto results = result_count(document);
    if (ImGui::BeginTable("##kpis", 4, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        kpi("##kpi-sources", "EVIDENCE FILES", std::to_string(document.sources.size()), "Audio sources in the case",
            cyui::Tone::neutral, Page::overview, state);
        ImGui::TableNextColumn();
        kpi("##kpi-results", "RESULTS", std::to_string(results), "Recorded analyses", cyui::Tone::neutral, Page::results, state);
        ImGui::TableNextColumn();
        kpi("##kpi-annotations", "ANNOTATIONS", std::to_string(document.annotations.size()), "Marked passages",
            cyui::Tone::neutral, Page::annotations, state);
        ImGui::TableNextColumn();
        const bool verified = data.replay && data.replay->matches_recorded;
        kpi("##kpi-integrity", "INTEGRITY", tr(!data.replay ? "Not verified" : verified ? "Verified" : "To review"),
            data.replay ? "Result of the last replay" : "Replay the case to verify it",
            !data.replay ? cyui::Tone::neutral : verified ? cyui::Tone::success : cyui::Tone::error, Page::integrity, state);
        ImGui::EndTable();
    }

    const auto wide = ImGui::GetContentRegionAvail().x > cyui::dp(900);
    if (ImGui::BeginTable("##overview-columns", wide ? 2 : 1, ImGuiTableFlags_SizingStretchProp)) {
        if (wide) {
            ImGui::TableSetupColumn("##main", ImGuiTableColumnFlags_WidthStretch, 1.7F);
            ImGui::TableSetupColumn("##side", ImGuiTableColumnFlags_WidthStretch, 1.0F);
        }
        ImGui::TableNextColumn();
        cyui::sectionTitle(tr("Evidence files").c_str());
        constexpr auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable("##sources", 5, flags)) {
            ImGui::TableSetupColumn(label("File").c_str(), ImGuiTableColumnFlags_WidthStretch, 2.2F);
            ImGui::TableSetupColumn(label("Format").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.2F);
            ImGui::TableSetupColumn(label("Duration").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.0F);
            ImGui::TableSetupColumn("SHA-256", ImGuiTableColumnFlags_WidthStretch, 1.4F);
            ImGui::TableSetupColumn("##action", ImGuiTableColumnFlags_WidthFixed, cyui::dp(96));
            ImGui::TableHeadersRow();
            for (const auto& source : document.sources) {
                const cyui::ScopedID id(source.sha256.c_str());
                const bool active = data.source && data.source->sha256 == source.sha256;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(detail::path_text(source.path.filename()).c_str());
                cyui::tooltip(detail::path_text(source.path).c_str());
                ImGui::TableNextColumn();
                const auto* first = source.media.audio_tracks.empty() ? nullptr : &source.media.audio_tracks.front();
                std::string format = source.media.container;
                if (first) format += " · " + first->codec + " · " + detail::hz(first->sample_rate);
                cyui::textDim("%s", format.c_str());
                ImGui::TableNextColumn();
                cyui::textDim("%s", source.media.duration_seconds ? format_time(*source.media.duration_seconds).c_str() : detail::absent);
                ImGui::TableNextColumn();
                cyui::textMono("%s", detail::short_hash(source.sha256).c_str());
                cyui::tooltip(source.sha256.c_str());
                ImGui::TableNextColumn();
                if (active) cyui::badge(tr("Active").c_str(), cyui::Tone::accent);
                else {
                    const cyui::ScopedDisabled disabled(data.busy);
                    if (cyui::button(label("Examine").c_str())) requests.emplace_back(SelectSource{source.sha256});
                }
            }
            ImGui::EndTable();
        }
        if (data.source) {
            cyui::space(6);
            draw_source("active-source", *data.source);
        }

        ImGui::TableNextColumn();
        case_card(state, data);
        if (track) {
            if (cyui::beginCard("##triage", tr("Quick triage").c_str())) {
                ImGui::PushTextWrapPos(0);
                cyui::textDim("%s", tr("Runs the container inspection, channel statistics, anomaly scan, discontinuity search "
                    "and provenance check on the whole track. The results are recorded in the case.").c_str());
                ImGui::PopTextWrapPos();
                cyui::space(4);
                if (cyui::iconTextButton(cyui::icon::play, label("Run quick triage").c_str(), cyui::Variant::primary)) {
                    for (auto& request : quick_triage(state, data, *track)) requests.push_back(std::move(request));
                    state.page = Page::results;
                }
            }
            cyui::endCard();
        }
        if (cyui::beginCard("##next", tr("Next steps").c_str())) {
            checklist_item(data.source != nullptr, "Open the evidence", nullptr, [] {});
            checklist_item(!document.information.empty(), "Describe the case", "Add details", [&] { begin_case_edit(state, document); });
            checklist_item(results > 0, "Run analyses", "Analyze", [&] { state.page = Page::signal; state.inspector_tab = 1; });
            checklist_item(!document.annotations.empty(), "Annotate relevant passages", "Annotate",
                [&] { state.page = Page::signal; state.inspector_tab = 2; });
            checklist_item(!data.case_path.empty() && !data.dirty, "Save the case", "Save",
                [&] { requests.emplace_back(FileAction::save_case); });
            checklist_item(data.replay && data.replay->matches_recorded, "Verify the case", "Verify",
                [&] { requests.emplace_back(FileAction::replay_case); });
            checklist_item(!document.information.conclusions.empty(), "Write the conclusions", "Conclusions",
                [&] { begin_case_edit(state, document); });
            checklist_item(false, "Export the report", "Export", [&] { requests.emplace_back(FileAction::export_html); });
        }
        cyui::endCard();
        if (track) points_card(state, data, *track, requests);
        ImGui::EndTable();
    }
    case_editor(state, data, requests);
}


// ---------------------------------------------------------------- Case details and points of interest

struct Cluster {
    FrameRange frames;
    std::vector<MarkerKind> kinds;
    std::size_t count{};
};

// Groups the indications of every tool that start within one second of the first one of a group, so that a point
// stays a precise moment even in speech, where indications follow each other closely. Passages where several
// different tools agree come first.
std::vector<Cluster> points_of_interest(std::vector<Marker> markers, int rate) {
    std::erase_if(markers, [](const Marker& marker) { return marker.kind == MarkerKind::annotation; });
    std::ranges::sort(markers, {}, [](const Marker& marker) { return marker.frames.begin; });
    const auto window = static_cast<std::uint64_t>(std::max(rate, 1));
    std::vector<Cluster> clusters;
    for (const auto& marker : markers) {
        if (clusters.empty() || marker.frames.begin > clusters.back().frames.begin + window) {
            clusters.push_back({marker.frames, {}, 0});
        }
        auto& cluster = clusters.back();
        // A long indication (a silence, a whole-range finding) must not stretch the point beyond its window.
        cluster.frames.end = std::max(cluster.frames.end, std::min(marker.frames.end, cluster.frames.begin + window));
        if (std::ranges::find(cluster.kinds, marker.kind) == cluster.kinds.end()) cluster.kinds.push_back(marker.kind);
        ++cluster.count;
    }
    std::ranges::stable_sort(clusters, [](const Cluster& a, const Cluster& b) {
        return a.kinds.size() != b.kinds.size() ? a.kinds.size() > b.kinds.size() : a.count > b.count;
    });
    return clusters;
}

void points_card(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests) {
    if (!data.document) return;
    const auto clusters = points_of_interest(detail::collect_markers(*data.document, data.source->sha256, track.stream_index),
        track.sample_rate);
    if (cyui::beginCard("##points", tr("Points of interest").c_str())) {
        if (clusters.empty()) {
            ImGui::PushTextWrapPos(0);
            cyui::textFaint("%s", tr("No indication yet. Run the quick triage or other analyses: the passages they flag are ranked here.").c_str());
            ImGui::PopTextWrapPos();
        } else {
            ImGui::PushTextWrapPos(0);
            cyui::textDim("%s", tr("Passages flagged by several different tools come first.").c_str());
            ImGui::PopTextWrapPos();
            const auto shown = std::min<std::size_t>(clusters.size(), 8);
            for (std::size_t i = 0; i < shown; ++i) {
                const auto& cluster = clusters[i];
                const cyui::ItemScope id(i);
                const auto when = detail::range_text(cluster.frames, track.sample_rate);
                if (cyui::linkText((when + "###point").c_str())) detail::focus_range(state, data, cluster.frames, requests);
                cyui::tooltip(tr("Show in signal").c_str());
                for (const auto kind : cluster.kinds) {
                    ImGui::SameLine();
                    cyui::textColoured(detail::marker_colour(kind), "%s", detail::tr(detail::marker_label(kind)).c_str());
                }
                if (cluster.kinds.size() > 1) {
                    ImGui::SameLine();
                    cyui::badge((std::to_string(cluster.kinds.size()) + " " + tr("tools")).c_str(), cyui::Tone::warning);
                }
            }
            if (clusters.size() > shown) cyui::textFaint("+%zu", clusters.size() - shown);
        }
    }
    cyui::endCard();
}

void case_card(WorkbenchState& state, const WorkbenchData& data) {
    const auto& document = *data.document;
    const auto& info = document.information;
    if (cyui::beginCard("##case-details", tr("Case details").c_str())) {
        if (info.empty()) {
            ImGui::PushTextWrapPos(0);
            cyui::textDim("%s", tr("Add the case reference, the examiner and your conclusions: they open the report.").c_str());
            ImGui::PopTextWrapPos();
        } else if (cyui::beginProperties("##case-information", 110)) {
            const std::pair<const char*, const std::string*> fields[]{{"Case reference", &info.reference}, {"Examiner", &info.examiner},
                {"Organization", &info.organization}, {"Requested by", &info.requester}, {"Evidence received", &info.received},
                {"Acquisition", &info.acquisition}, {"Conclusions", &info.conclusions}};
            for (const auto& [name, value] : fields) {
                if (value->empty()) continue;
                cyui::property(tr(name).c_str());
                const auto line = value->substr(0, value->find_first_of("\r\n"));
                ImGui::TextUnformatted(line.size() > 90 ? (line.substr(0, 90) + "…").c_str() : line.c_str());
                if (line != *value || line.size() > 90) cyui::tooltip(value->c_str());
            }
            cyui::endProperties();
        }
        const cyui::ScopedDisabled disabled(data.busy);
        if (cyui::iconTextButton(cyui::icon::edit, label(info.empty() ? "Add details" : "Edit details").c_str())) {
            begin_case_edit(state, document);
        }
    }
    cyui::endCard();
}

void case_editor(WorkbenchState& state, const WorkbenchData& data, std::vector<Request>& requests) {
    if (!data.document || !state.editing_case) return;
    if (cyui::beginModal(label("Case details").c_str(), &state.editing_case, 640)) {
        auto& info = state.information_draft;
        if (cyui::beginProperties("##case-editor", 150)) {
            cyui::property(tr("Title").c_str());
            ImGui::SetNextItemWidth(-1);
            detail::input_text("##title", state.title_draft);
            const std::pair<const char*, std::string*> lines[]{{"Case reference", &info.reference}, {"Examiner", &info.examiner},
                {"Organization", &info.organization}, {"Requested by", &info.requester}, {"Evidence received", &info.received}};
            for (const auto& [name, value] : lines) {
                const cyui::ScopedID id(name);
                cyui::property(tr(name).c_str());
                ImGui::SetNextItemWidth(-1);
                detail::input_text("##value", *value);
            }
            cyui::property(tr("Acquisition").c_str(), tr("How, when and from whom the evidence was obtained, seals and media.").c_str());
            detail::input_text("##acquisition", info.acquisition, nullptr, true, cyui::dp(70));
            cyui::property(tr("Conclusions").c_str(), tr("Your findings in plain words. They appear at the top of the report.").c_str());
            detail::input_text("##conclusions", info.conclusions, nullptr, true, cyui::dp(130));
            cyui::endProperties();
        }
        if (cyui::modalButtons("Save", "Cancel") == 1) {
            requests.emplace_back(EditCase{state.title_draft, state.information_draft, data.document->report});
        }
        cyui::endModal();
    }
}

// ---------------------------------------------------------------- Signal page

void inspector_selection(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests) {
    const auto rate = track.sample_rate;
    const auto limit = data.frame_count.value_or(maximum_frame);
    cyui::sectionTitle(tr("Range").c_str());
    {
        const std::string whole = tr("Whole track");
        const std::string part = tr("Selection");
        const char* modes[]{whole.c_str(), part.c_str()};
        int mode = state.use_range ? 1 : 0;
        if (cyui::segmented("##range-mode", modes, 2, &mode, -1)) state.use_range = mode == 1;
    }
    if (state.use_range) {
        time_unit_switch(state);
        if (cyui::beginProperties("##range", 92)) {
            edit_range(state.frames, rate, state.time_unit, limit);
            cyui::endProperties();
        }
        if (cyui::iconTextButton(cyui::icon::zoomIn, label("Zoom to selection").c_str(), cyui::Variant::ghost)) {
            detail::focus_range(state, data, state.frames, requests);
        }
    } else {
        const auto end = track_end(data);
        const auto text = end && rate > 0 ? tr("Length") + " " + format_time(static_cast<double>(end) / rate) : tr("Length not yet known");
        cyui::textDim("%s", text.c_str());
        cyui::textFaint("%s", tr("Drag on the waveform to select a passage.").c_str());
    }

    cyui::sectionTitle(tr("Channels").c_str());
    if (cyui::beginProperties("##channels", 92)) {
        edit_channel(state.channel, track.channels);
        cyui::endProperties();
    }

    cyui::sectionTitle(tr("Frequency band").c_str());
    cyui::toggleSwitch(label("Limit to a band").c_str(), &state.use_band);
    cyui::helpMarker(tr("Used to listen to a band, for spectral peaks and for filtered excerpts.").c_str());
    if (state.use_band && cyui::beginProperties("##band", 92)) {
        edit_band(state.band, rate);
        cyui::endProperties();
    }
    detail::region_section(state, data, track, requests);

    cyui::sectionTitle(tr("Listen").c_str());
    const bool can_play = data.playback_available && !data.busy;
    {
        const cyui::ScopedDisabled disabled(!can_play && !data.playing);
        if (data.playing) {
            if (cyui::iconTextButton(cyui::icon::stop, label("Stop").c_str())) requests.emplace_back(FileAction::stop_playback);
        } else if (cyui::iconTextButton(cyui::icon::play, label(state.use_range ? "Play selection" : "Play from cursor").c_str())) {
            if (auto request = playback_request(state, data)) requests.push_back(std::move(*request));
        }
    }
    if (!data.playback_available) cyui::textFaint("%s", tr("No audio output is available.").c_str());
    else if (state.use_band) cyui::textFaint("%s", tr("Playback is filtered to the band.").c_str());
    auto& listening = state.listening;
    const auto before = listening;
    if (cyui::beginProperties("##listening", 92)) {
        cyui::property(tr("Loop").c_str());
        cyui::toggleSwitch(label("Repeat the passage").c_str(), &listening.loop);
        cyui::property(tr("Speed").c_str(), tr("Slows down or speeds up playback. The pitch changes with the speed.").c_str());
        cyui::sliderBar("##speed", &listening.speed, 0.25F, 2.0F, "%.2fx", -1);
        cyui::property(tr("Normalize").c_str(), tr("Raises the passage so that its peak reaches -1 dBFS, to hear faint speech.").c_str());
        cyui::toggleSwitch(label("Peak to -1 dBFS").c_str(), &listening.normalize);
        cyui::property(tr("Gain").c_str());
        cyui::sliderBar("##gain", &listening.gain_db, -24, 30, "%+.0f dB", -1);
        cyui::property(tr("Noise reduction").c_str(), tr("Spectral subtraction estimated on the quietest parts of the passage. "
            "It eases listening but can create artefacts: never use it to judge the evidence.").c_str());
        cyui::toggleSwitch(label("Reduce steady noise").c_str(), &listening.reduce_noise);
        if (listening.reduce_noise) {
            cyui::property(tr("Strength").c_str());
            cyui::sliderBar("##noise-strength", &listening.noise_reduction, 0.1F, 1.0F, "%.0f %%", -1);
        }
        cyui::endProperties();
    }
    detail::processing_chain(state, data, track, requests);
    listening.speed = std::clamp(listening.speed, 0.25F, 2.0F);
    listening.noise_reduction = std::clamp(listening.noise_reduction, 0.1F, 1.0F);
    if (data.playing && (listening.loop != before.loop || listening.speed != before.speed)) {
        requests.emplace_back(PlaybackSettings{listening});
    }
    if (data.playing && (listening.normalize != before.normalize || listening.gain_db != before.gain_db
        || listening.reduce_noise != before.reduce_noise || listening.noise_reduction != before.noise_reduction
        || !(listening.chain == before.chain))) {
        cyui::textFaint("%s", tr("Play again to apply the new settings.").c_str());
    }
    cyui::textFaint("%s", tr("Listening aids never change the evidence or the recorded results.").c_str());
}

void input_row(ToolInput input, const WorkbenchData& data, std::vector<Request>& requests, bool required) {
    const char* name = input == ToolInput::comparison ? "Second recording"
        : input == ToolInput::enf_reference ? "ENF reference" : input == ToolInput::plugin_reference ? "Reference recording" : "C2PA sidecar";
    const char* help = input == ToolInput::comparison ? "The other recording to align with the active one."
        : input == ToolInput::enf_reference ? "A JSON file with cadence_seconds and frequencies_hz from the grid operator."
        : input == ToolInput::plugin_reference ? "Another recording used by the tool, added to the case as a source."
        : "A binary .c2pa manifest store, when the credentials are not embedded in the file.";
    std::filesystem::path path;
    if (data.inputs) {
        path = input == ToolInput::comparison ? data.inputs->comparison
            : input == ToolInput::enf_reference ? data.inputs->enf_reference
            : input == ToolInput::plugin_reference ? data.inputs->plugin_reference : data.inputs->c2pa_sidecar;
    }
    const cyui::ScopedID id(static_cast<int>(input));
    cyui::property(tr(name).c_str(), tr(help).c_str());
    if (path.empty()) {
        if (cyui::button(label(required ? "Choose…" : "Choose (optional)…").c_str(), cyui::Variant::outline, {-1, 0})) {
            requests.emplace_back(ChooseInput{input, false});
        }
    } else {
        const auto name_text = detail::path_text(path.filename());
        const auto clear = cyui::dp(26);
        if (cyui::button((name_text + "###file").c_str(), cyui::Variant::secondary, {-clear, 0})) requests.emplace_back(ChooseInput{input, false});
        cyui::tooltip(detail::path_text(path).c_str());
        ImGui::SameLine(0, cyui::dp(2));
        if (cyui::iconButton(cyui::icon::close, tr("Clear").c_str())) requests.emplace_back(ChooseInput{input, true});
    }
}

void tool_list(WorkbenchState& state, const WorkbenchData& data) {
    ImGui::SetNextItemWidth(-1);
    detail::input_text("##tool-filter", state.tool_filter, tr("Search tools…").c_str());
    cyui::TextFilter filter;
    filter.query = state.tool_filter;
    const char* category = nullptr;
    for (const auto& info : tool_catalog()) {
        const auto tool = info.tool;
        if (!filter.matches(tr(info.label), std::string(info.label) + " " + tr(info.summary) + " " + tr(info.category))) continue;
        if (!category || std::string_view(category) != info.category) {
            category = info.category;
            cyui::space(2);
            const auto upper = detail::upper_text(tr(category));
            cyui::overline(upper.c_str());
        }
        const bool enabled = available(data, tool);
        const cyui::ScopedDisabled disabled(!enabled);
        const auto row = (cyui::iconsAvailable() ? std::string(info.icon) + "   " : std::string()) + tr(info.label)
            + "###tool" + std::to_string(static_cast<int>(tool));
        if (ImGui::Selectable(row.c_str(), state.plugin.empty() && state.tool == tool, ImGuiSelectableFlags_None)) {
            state.tool = tool;
            state.plugin.clear();
        }
        if (!enabled) cyui::tooltip(tr("This tool is unavailable in this build.").c_str());
        else cyui::tooltip(tr(info.summary).c_str());
    }
    detail::plugin_tool_rows(state, data, filter);
}

void inspector_analyze(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests) {
    if (!data.tools.empty() && !available(data, state.tool)) state.tool = data.tools.front();
    tool_list(state, data);
    cyui::space(6);
    if (!state.plugin.empty() && detail::plugin_card(state, data, track, requests)) return;
    const auto& info = tool_info(state.tool);
    if (cyui::beginCard("##tool-card", nullptr, 0, cyui::Tone::neutral)) {
        cyui::heading(tr(info.label).c_str(), 3);
        ImGui::PushTextWrapPos(0);
        cyui::textDim("%s", tr(info.summary).c_str());
        ImGui::PopTextWrapPos();
        cyui::space(4);
        if (cyui::beginProperties("##tool-scope", 92)) {
            cyui::property(tr("Reads").c_str());
            std::string scope;
            const auto rate = track.sample_rate;
            if (info.scope == ToolScope::whole_file) scope = tr("The whole file");
            else if (!state.use_range) scope = tr("The whole track");
            else if (info.scope == ToolScope::from_start) scope = tr("From the start to") + " " + format_frames_as_time(state.frames.end, rate);
            else scope = detail::range_text(state.frames, rate);
            ImGui::PushTextWrapPos(0);
            ImGui::TextUnformatted(scope.c_str());
            ImGui::PopTextWrapPos();
            if (info.uses_channel) {
                cyui::property(tr("Channels").c_str());
                ImGui::TextUnformatted(detail::channel_text(state.channel).c_str());
            }
            if (info.uses_band || info.requires_band) {
                cyui::property(tr("Band").c_str());
                if (tool_band(state, info)) ImGui::TextUnformatted((detail::hz(state.band.low_hz) + " – " + detail::hz(state.band.high_hz)).c_str());
                else cyui::textDim("%s", tr("Whole spectrum").c_str());
            }
            if (info.input) input_row(*info.input, data, requests, info.input_required);
            if (info.uses_fft) edit_fourier(state.fourier, rate);
            if (info.requires_band && !state.use_band) {
                cyui::property("");
                if (cyui::linkText(label("Set the band in the Selection tab").c_str())) {
                    state.use_band = true;
                    state.inspector_tab = 0;
                }
            }
            cyui::endProperties();
        }
        if (info.scope == ToolScope::from_start && state.use_range && state.frames.begin > 0) {
            cyui::callout(cyui::Tone::info, tr("This tool always starts at the beginning of the track; only the end of the selection is used.").c_str());
        }
        const auto check = validate(state, data, track, info);
        if (!check.message.empty()) cyui::callout(check.ok ? check.tone : cyui::Tone::warning, check.message.c_str());
        cyui::space(4);
        const cyui::ScopedDisabled disabled(!check.ok);
        const auto run = label(data.busy ? "Queue analysis" : "Run analysis", "run-analysis");
        if (cyui::iconTextButton(cyui::icon::play, run.c_str(), cyui::Variant::primary, {-1, 0})) {
            requests.emplace_back(build_request(state, track, info));
        }
        cyui::tooltip(tr("Ctrl+Enter").c_str());
    }
    cyui::endCard();
}

void edit_annotation(Annotation& annotation, const AudioTrack& track, WorkbenchState& state, std::uint64_t limit) {
    if (!cyui::beginProperties("##annotation-properties", 92)) return;
    cyui::property(tr("Label").c_str());
    ImGui::SetNextItemWidth(-1);
    detail::input_text("##label", annotation.label, tr("Short title").c_str());
    cyui::property(tr("Note").c_str());
    detail::input_text("##note", annotation.note, nullptr, true, cyui::dp(90));
    edit_range(annotation.frames, track.sample_rate, state.time_unit, limit, true);
    edit_channel(annotation.channel, track.channels);
    cyui::property(tr("Band").c_str());
    bool has_band = annotation.band.has_value();
    if (cyui::toggleSwitch(label("Frequency band").c_str(), &has_band)) {
        if (has_band) annotation.band = state.use_band ? state.band : FrequencyBand{0, track.sample_rate / 2.0};
        else annotation.band.reset();
    }
    if (annotation.band) edit_band(*annotation.band, track.sample_rate);
    cyui::endProperties();
}

bool annotation_valid(const Annotation& draft, const WorkbenchData& data, const AudioTrack& track) {
    return !draft.label.empty() && draft.frames.begin <= draft.frames.end
        && (!data.frame_count || draft.frames.end <= *data.frame_count)
        && (!draft.band || band_valid(*draft.band, track.sample_rate))
        && (draft.channel.mode != ChannelMode::difference || draft.channel.channel != draft.channel.other_channel);
}

void annotation_editor(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests) {
    auto& draft = *state.annotation;
    cyui::sectionTitle(tr(draft.id.empty() ? "New annotation" : "Edit annotation").c_str());
    edit_annotation(draft, track, state, data.frame_count.value_or(maximum_frame));
    const bool valid = annotation_valid(draft, data, track);
    if (draft.label.empty()) cyui::textFaint("%s", tr("Give the annotation a label to save it.").c_str());
    {
        const cyui::ScopedDisabled disabled(!valid);
        if (cyui::primaryButton(label("Save annotation").c_str())) {
            state.selected_annotation = draft.id;
            requests.emplace_back(SaveAnnotation{std::move(draft)});
            state.annotation.reset();
            return;
        }
    }
    ImGui::SameLine();
    if (cyui::button(label("Discard draft").c_str())) state.annotation.reset();
}

Annotation new_annotation(const WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track) {
    const auto start = data.playhead.value_or(0);
    Annotation annotation;
    annotation.source_sha256 = data.source->sha256;
    annotation.stream_index = track.stream_index;
    annotation.frames = state.use_range ? state.frames : FrameRange{start, start};
    if (state.use_band) annotation.band = state.band;
    annotation.channel = state.channel;
    return annotation;
}

void inspector_annotate(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests) {
    if (state.annotation) {
        annotation_editor(state, data, track, requests);
    } else {
        ImGui::PushTextWrapPos(0);
        cyui::textDim("%s", tr(state.use_range ? "Create an annotation for the selected passage."
            : "Create an annotation at the cursor, or select a passage first.").c_str());
        ImGui::PopTextWrapPos();
        const cyui::ScopedDisabled disabled(data.source->sha256.empty() || data.busy);
        if (cyui::iconTextButton(cyui::icon::tag, label("New annotation").c_str(), cyui::Variant::primary, {-1, 0})) {
            state.annotation = new_annotation(state, data, track);
        }
    }
    cyui::sectionTitle(tr("Annotations of this track").c_str());
    bool any = false;
    if (data.document) {
        for (const auto& annotation : data.document->annotations) {
            if (annotation.source_sha256 != data.source->sha256 || annotation.stream_index != track.stream_index) continue;
            any = true;
            const cyui::ScopedID id(annotation.id.c_str());
            const auto text = annotation.label + "###row";
            if (ImGui::Selectable(text.c_str(), state.selected_annotation == annotation.id, ImGuiSelectableFlags_AllowDoubleClick)) {
                state.selected_annotation = annotation.id;
                detail::focus_range(state, data, annotation.frames, requests);
                if (ImGui::IsMouseDoubleClicked(0)) state.annotation = annotation;
            }
            if (!annotation.note.empty()) cyui::tooltip(annotation.note.c_str());
            ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.5F);
            cyui::textDim("%s", detail::range_text(annotation.frames, track.sample_rate).c_str());
        }
    }
    if (!any) cyui::textFaint("%s", tr("No annotations yet.").c_str());
    else cyui::textFaint("%s", tr("Click to go to an annotation, double-click to edit it.").c_str());
}

void signal_toolbar(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests) {
    auto& signal = state.signal;
    if (cyui::beginToolbar("##signal-toolbar")) {
        if (cyui::iconButton(cyui::icon::tag, tr("Show annotations and findings").c_str(), signal.show_markers)) signal.show_markers = !signal.show_markers;
        ImGui::SameLine(0, cyui::dp(2));
        if (cyui::iconButton(cyui::icon::grid, tr("Show the spectrogram").c_str(), signal.show_spectrogram)) signal.show_spectrogram = !signal.show_spectrogram;
        ImGui::SameLine(0, cyui::dp(2));
        if (cyui::iconButton(cyui::icon::equalizer, tr("Show the average spectrum").c_str(), signal.show_spectrum)) signal.show_spectrum = !signal.show_spectrum;
        ImGui::SameLine(0, cyui::dp(2));
        if (cyui::iconButton(cyui::icon::sort, tr("Logarithmic frequency scale").c_str(), signal.log_frequency)) signal.log_frequency = !signal.log_frequency;
        ImGui::SameLine(0, cyui::dp(2));
        {
            const cyui::ScopedDisabled disabled(!signal.reference);
            const auto tip = tr(signal.reference ? "Clear the measurement reference" : "Right click the spectrogram to set a measurement reference");
            if (cyui::iconButton(cyui::icon::ruler, tip.c_str(), signal.reference.has_value())) signal.reference.reset();
        }
        cyui::toolbarSeparator();
        const auto rate = track.sample_rate;
        {
            const cyui::ScopedDisabled disabled(!selection(state));
            if (cyui::iconButton(cyui::icon::zoomIn, tr("Zoom to the selection").c_str())) detail::focus_range(state, data, state.frames, requests);
        }
        ImGui::SameLine(0, cyui::dp(2));
        if (cyui::iconButton(cyui::icon::zoomOut, tr("Show the whole loaded range").c_str()) && data.signal) {
            signal.waveform.view = {static_cast<double>(data.signal->coverage.begin) / data.signal->sample_rate,
                static_cast<double>(data.signal->coverage.end) / data.signal->sample_rate};
        }
        ImGui::SameLine(0, cyui::dp(2));
        {
            const cyui::ScopedDisabled disabled(data.busy || !data.signal || rate <= 0);
            if (cyui::iconButton(cyui::icon::refresh, tr("Load the visible range in full detail").c_str()) && data.signal && rate > 0) {
                const auto& view = signal.waveform.view;
                const auto end = track_end(data);
                auto begin = static_cast<std::uint64_t>(std::max(0.0, view.min) * rate);
                auto stop = static_cast<std::uint64_t>(std::max(0.0, view.max) * rate);
                if (end) stop = std::min(stop, end);
                if (stop > begin) {
                    AnalysisRequest request{Tool::signal_preview, track.stream_index, FrameRange{begin, stop}, state.channel, state.fourier, {}};
                    requests.emplace_back(ViewRequest{request});
                }
            }
        }
        cyui::toolbarSeparator();
        if (data.signal && rate > 0) {
            ImGui::AlignTextToFramePadding();
            const auto text = tr("Loaded") + "  " + detail::range_text(data.signal->coverage, rate);
            cyui::textDim("%s", text.c_str());
        }
        const auto slider = cyui::dp(150);
        ImGui::SameLine();
        cyui::alignRight(slider + ImGui::CalcTextSize(tr("Floor").c_str()).x + cyui::dp(8));
        ImGui::AlignTextToFramePadding();
        cyui::textDim("%s", tr("Floor").c_str());
        ImGui::SameLine();
        cyui::sliderBar("##floor", &signal.spectrogram_floor_db, -160, -40, "%.0f dB", slider);
        cyui::tooltip(tr("Lowest level shown in the spectrogram. Raise it to hide background noise.").c_str());
    }
    cyui::endToolbar();
}

void signal_views(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests) {
    const auto markers = data.document && data.source ? detail::collect_markers(*data.document, data.source->sha256, track.stream_index)
                                                      : std::vector<Marker>{};
    if (data.overview && data.overview->frames) {
        const auto loaded = data.signal ? std::optional{data.signal->coverage} : std::nullopt;
        const auto picked = detail::draw_navigator("navigator", *data.overview, loaded, selection(state), data.playhead,
            state.signal.show_markers ? std::span<const Marker>(markers) : std::span<const Marker>{});
        if (picked && !data.busy) {
            AnalysisRequest request{Tool::signal_preview, track.stream_index, picked, state.channel, state.fourier, {}};
            requests.emplace_back(ViewRequest{request});
        }
        cyui::space(4);
    }
    if (!data.signal) {
        cyui::emptyState(tr("No detailed view").c_str(), tr(data.busy ? "Preparing the signal…"
            : "Choose a range in the overview above, or run Signal preview.").c_str(), cyui::icon::audio);
        return;
    }
    if (!state.signal.waveform.selecting && data.signal->sample_rate > 0) {
        const auto rate = static_cast<double>(data.signal->sample_rate);
        state.signal.waveform.selection = state.use_range && state.frames.end > state.frames.begin
            ? cyui::Range{state.frames.begin / rate, state.frames.end / rate} : cyui::Range{0, 0};
    }
    const auto tracks = detail::overlay_tracks(state, data);
    const auto result = draw_signal("signal", state.signal, *data.signal, data.playhead, markers, tracks,
        data.spectrogram_detail, data.refine_spectrogram_on_zoom && !data.busy && requests.empty());
    if (result.region) state.signal.regions.push_back(*result.region);
    if (result.seek) requests.emplace_back(Seek{track.stream_index, *result.seek});
    if (result.selection && result.selection->begin < result.selection->end) {
        state.frames = *result.selection;
        state.use_range = true;
    } else if (result.selection_cleared) {
        state.use_range = false;
    }
    if (result.marker && *result.marker < markers.size()) {
        const auto& marker = markers[*result.marker];
        if (marker.kind == MarkerKind::annotation) state.selected_annotation = marker.result_id;
        else state.selected_result = marker.result_id;
        if (marker.frames.end > marker.frames.begin) {
            state.frames = marker.frames;
            state.use_range = true;
        }
        requests.emplace_back(Seek{track.stream_index, marker.frames.begin});
    }
    if (result.spectrogram_request) requests.emplace_back(*result.spectrogram_request);
}

void signal_page(WorkbenchState& state, const WorkbenchData& data, std::vector<Request>& requests) {
    const auto* track = active_track(data);
    if (!track) {
        cyui::emptyState(tr("No audio stream").c_str(), tr("Open an audio file or a saved case.").c_str(), cyui::icon::audio);
        return;
    }
    const auto& source = *data.source;
    {
        cyui::heading(detail::path_text(source.path.filename()).c_str(), 3);
        ImGui::SameLine();
        const auto info = track->codec + "  ·  " + detail::hz(track->sample_rate) + "  ·  " + std::to_string(track->channels) + " "
            + tr(track->channels == 1 ? "channel" : "channels") + (track->bits_per_sample ? "  ·  " + std::to_string(*track->bits_per_sample) + " bits" : "");
        cyui::textDim("%s", info.c_str());
        if (source.media.audio_tracks.size() > 1) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(cyui::dp(170));
            const auto current = tr("Stream") + " " + std::to_string(track->stream_index) + " · " + track->codec;
            const cyui::ScopedDisabled disabled(data.busy);
            if (ImGui::BeginCombo("##audio-stream", current.c_str())) {
                for (const auto& option : source.media.audio_tracks) {
                    const cyui::ScopedID id(option.stream_index);
                    const auto text = tr("Stream") + " " + std::to_string(option.stream_index) + " · " + option.codec + " · "
                        + std::to_string(option.channels) + " ch";
                    if (ImGui::Selectable(text.c_str(), option.stream_index == track->stream_index)
                        && option.stream_index != track->stream_index) requests.emplace_back(SelectStream{option.stream_index});
                }
                ImGui::EndCombo();
            }
        }
    }
    signal_toolbar(state, data, *track, requests);

    const auto avail = ImGui::GetContentRegionAvail();
    const auto inspector = std::clamp(avail.x * 0.3F, cyui::dp(300), cyui::dp(380));
    const bool side = avail.x >= cyui::dp(760);
    if (side) {
        ImGui::BeginChild("##views", {avail.x - inspector - ImGui::GetStyle().ItemSpacing.x, 0}, ImGuiChildFlags_None,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        signal_views(state, data, *track, requests);
        ImGui::EndChild();
        ImGui::SameLine();
    } else {
        ImGui::BeginChild("##views", {0, std::max(cyui::dp(420), avail.y * 0.62F)}, ImGuiChildFlags_None,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        signal_views(state, data, *track, requests);
        ImGui::EndChild();
    }
    const cyui::ScopedColor ground(ImGuiCol_ChildBg, cyui::palette().bg2);
    ImGui::BeginChild("##inspector", {side ? inspector : 0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    {
        const std::string a = tr("Selection");
        const std::string b = tr("Analyze");
        const std::string c = tr("Annotate");
        const char* tabs[]{a.c_str(), b.c_str(), c.c_str()};
        state.inspector_tab = std::clamp(state.inspector_tab, 0, 2);
        cyui::segmented("##inspector-tab", tabs, 3, &state.inspector_tab, -1);
        cyui::space(4);
        switch (state.inspector_tab) {
        case 0: inspector_selection(state, data, *track, requests); break;
        case 1: inspector_analyze(state, data, *track, requests); break;
        default: inspector_annotate(state, data, *track, requests); break;
        }
    }
    ImGui::EndChild();
}

// ---------------------------------------------------------------- Annotations page

void annotations_page(WorkbenchState& state, const WorkbenchData& data, std::vector<Request>& requests) {
    if (!data.document || (data.document->annotations.empty() && !state.annotation)) {
        cyui::emptyState(tr("No annotations").c_str(), tr("Select a passage on the Signal page, then use Annotate to describe it.").c_str(),
            cyui::icon::tag);
        return;
    }
    const auto& document = *data.document;
    const auto avail = ImGui::GetContentRegionAvail();
    const auto editor = std::clamp(avail.x * 0.38F, cyui::dp(320), cyui::dp(460));
    const bool side = avail.x > cyui::dp(820);
    ImGui::BeginChild("##annotation-list", {side ? avail.x - editor - ImGui::GetStyle().ItemSpacing.x : 0, side ? 0 : avail.y * 0.5F});
    ImGui::SetNextItemWidth(-1);
    detail::input_text("##annotation-filter", state.annotation_filter, tr("Filter annotations…").c_str());
    cyui::TextFilter filter;
    filter.query = state.annotation_filter;
    constexpr auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY
        | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##annotations", 4, flags)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(label("Label").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.6F);
        ImGui::TableSetupColumn(label("Time").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.6F);
        ImGui::TableSetupColumn(label("Source").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.2F);
        ImGui::TableSetupColumn(label("Note").c_str(), ImGuiTableColumnFlags_WidthStretch, 2.0F);
        ImGui::TableHeadersRow();
        for (const auto& annotation : document.annotations) {
            const auto* source = detail::find_source(document, annotation.source_sha256);
            const auto source_name = source ? detail::path_text(source->path.filename()) : detail::short_hash(annotation.source_sha256);
            if (!filter.matches(annotation.label, annotation.note + " " + source_name)) continue;
            const cyui::ScopedID id(annotation.id.c_str());
            const auto rate = detail::sample_rate_of(document, annotation.source_sha256, annotation.stream_index);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const bool selected = state.selected_annotation == annotation.id;
            const auto row = (cyui::iconsAvailable() ? std::string(cyui::icon::tag) + "  " : std::string()) + annotation.label + "###row";
            if (ImGui::Selectable(row.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                state.selected_annotation = annotation.id;
                if (!state.annotation || state.annotation->id != annotation.id) state.annotation = annotation;
                state.confirm_delete = false;
                if (ImGui::IsMouseDoubleClicked(0) && data.source && data.source->sha256 == annotation.source_sha256) {
                    detail::focus_range(state, data, annotation.frames, requests);
                }
            }
            ImGui::TableNextColumn();
            cyui::textDim("%s", detail::range_text(annotation.frames, rate).c_str());
            ImGui::TableNextColumn();
            cyui::textDim("%s", source_name.c_str());
            ImGui::TableNextColumn();
            const auto note = annotation.note.substr(0, annotation.note.find_first_of("\r\n"));
            cyui::textDim("%s", note.c_str());
            if (!annotation.note.empty()) cyui::tooltip(annotation.note.c_str());
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    if (side) ImGui::SameLine();
    const cyui::ScopedColor ground(ImGuiCol_ChildBg, cyui::palette().bg2);
    ImGui::BeginChild("##annotation-editor", {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    if (!state.annotation) {
        cyui::emptyState(tr("No annotation selected").c_str(), tr("Select an annotation in the list to read or edit it.").c_str());
    } else {
        auto& draft = *state.annotation;
        const auto* source = detail::find_source(document, draft.source_sha256);
        const auto* track = source ? detail::find_track(*source, draft.stream_index) : nullptr;
        if (!track) {
            cyui::callout(cyui::Tone::warning, tr("The source of this annotation is not in the case.").c_str());
        } else {
            const bool active = data.source && data.source->sha256 == draft.source_sha256;
            cyui::sectionTitle(tr(draft.id.empty() ? "New annotation" : "Edit annotation").c_str());
            const auto limit = active ? data.frame_count.value_or(maximum_frame) : maximum_frame;
            time_unit_switch(state);
            edit_annotation(draft, *track, state, limit);
            const bool valid = !draft.label.empty() && draft.frames.begin <= draft.frames.end
                && (!draft.band || band_valid(*draft.band, track->sample_rate))
                && (draft.channel.mode != ChannelMode::difference || draft.channel.channel != draft.channel.other_channel);
            {
                const cyui::ScopedDisabled disabled(!valid || data.busy);
                if (cyui::primaryButton(label("Save annotation").c_str())) {
                    state.selected_annotation = draft.id;
                    requests.emplace_back(SaveAnnotation{draft});
                }
            }
            ImGui::SameLine();
            {
                const cyui::ScopedDisabled disabled(!active);
                if (cyui::button(label("Show in signal").c_str())) detail::focus_range(state, data, draft.frames, requests);
                if (!active) cyui::tooltip(tr("Open its source from the Overview page first.").c_str());
            }
            if (!draft.id.empty()) {
                ImGui::SameLine();
                const cyui::ScopedDisabled disabled(data.busy);
                if (cyui::dangerButton(label("Delete").c_str())) state.confirm_delete = true;
            }
            if (state.confirm_delete) {
                cyui::callout(cyui::Tone::warning, tr("Delete this annotation from the case? The audio is not affected.").c_str());
                if (cyui::dangerButton(label("Delete annotation").c_str())) {
                    requests.emplace_back(DeleteAnnotation{draft.id});
                    state.annotation.reset();
                    state.selected_annotation.clear();
                    state.confirm_delete = false;
                }
                ImGui::SameLine();
                if (cyui::button(label("Keep").c_str())) state.confirm_delete = false;
            }
        }
    }
    ImGui::EndChild();
}

void page_switcher(WorkbenchState& state, const WorkbenchData& data) {
    std::array<std::string, 5> names;
    std::array<const char*, 5> labels{};
    for (int i = 0; i < 5; ++i) {
        const auto page = static_cast<Page>(i);
        names[static_cast<std::size_t>(i)] = tr(page_label(page));
        if (page == Page::results && data.document) names[static_cast<std::size_t>(i)] += " (" + std::to_string(result_count(*data.document)) + ")";
        labels[static_cast<std::size_t>(i)] = names[static_cast<std::size_t>(i)].c_str();
    }
    int page = static_cast<int>(state.page);
    if (cyui::segmented("##pages", labels.data(), 5, &page, -1)) state.page = static_cast<Page>(page);
}

} // namespace

namespace detail {

void tool_input_row(ToolInput input, const WorkbenchData& data, std::vector<Request>& requests, bool required) {
    input_row(input, data, requests, required);
}

void focus_range(WorkbenchState& state, const WorkbenchData& data, FrameRange frames, std::vector<Request>& requests) {
    state.page = Page::signal;
    if (frames.end > frames.begin) {
        state.frames = frames;
        state.use_range = true;
    }
    requests.emplace_back(Seek{data.stream_index, frames.begin});
    const auto* track = active_track(data);
    const auto rate = rate_of(data, track);
    if (rate <= 0) return;
    const auto total = track_end(data);
    const auto length = std::max<std::uint64_t>(frames.end - std::min(frames.end, frames.begin), static_cast<std::uint64_t>(rate) / 2);
    const auto pad = length / 2;
    const auto begin = frames.begin > pad ? frames.begin - pad : 0;
    auto end = frames.begin + length + pad;
    if (total) end = std::min(end, total);
    if (end <= begin) return;
    const bool covered = data.signal && begin >= data.signal->coverage.begin && end <= data.signal->coverage.end;
    const auto coverage = data.signal ? data.signal->coverage.end - data.signal->coverage.begin : 0;
    if (covered && (end - begin) * 40 >= coverage) {
        state.signal.waveform.view = {static_cast<double>(begin) / rate, static_cast<double>(end) / rate};
    } else if (!data.busy && track) {
        AnalysisRequest request{Tool::signal_preview, track->stream_index, FrameRange{begin, end}, state.channel, state.fourier, {}};
        requests.emplace_back(ViewRequest{request});
    }
}

} // namespace detail

void begin_case_edit(WorkbenchState& state, const CaseDocument& document) {
    state.title_draft = document.title;
    state.information_draft = document.information;
    state.editing_case = true;
    state.page = Page::overview;
}

std::optional<Request> playback_request(const WorkbenchState& state, const WorkbenchData& data) {
    const auto* track = active_track(data);
    if (!track || !data.playback_available) return std::nullopt;
    if (data.playing) return Request{FileAction::stop_playback};
    if (data.busy) return std::nullopt;
    const bool band = state.use_band && band_valid(state.band, track->sample_rate);
    if (state.channel.mode == ChannelMode::difference && state.channel.channel == state.channel.other_channel) return std::nullopt;
    AnalysisRequest request{band ? Tool::filtered_excerpt : Tool::signal_preview, track->stream_index, selection(state),
        state.channel, state.fourier, band ? std::optional{state.band} : std::nullopt};
    return Request{Audition{request, detail::resolved_listening(state, data)}};
}

std::optional<Request> analysis_request(const WorkbenchState& state, const WorkbenchData& data) {
    const auto* track = active_track(data);
    if (!track) return std::nullopt;
    if (!state.plugin.empty()) return detail::plugin_request(state, data);
    const auto& info = tool_info(state.tool);
    if (!validate(state, data, *track, info).ok) return std::nullopt;
    return Request{build_request(state, *track, info)};
}

std::vector<Request> draw_command_bar(const char* id, WorkbenchState& state, const WorkbenchData& data) {
    const cyui::ScopedID scope(id);
    std::vector<Request> requests;
    synchronize(state, data, active_track(data));
    command_bar(state, data, requests, true);
    return requests;
}

std::vector<Request> draw_page(const char* id, Page page, WorkbenchState& state, const WorkbenchData& data) {
    const cyui::ScopedID scope(id);
    std::vector<Request> requests;
    synchronize(state, data, active_track(data));
    if (!data.error.empty()) {
        const std::string error(data.error);
        cyui::callout(cyui::Tone::error, error.c_str());
    }
    switch (page) {
    case Page::overview: overview_page(state, data, requests); break;
    case Page::signal: signal_page(state, data, requests); break;
    case Page::results: detail::results_page(state, data, requests); break;
    case Page::annotations: annotations_page(state, data, requests); break;
    case Page::integrity: detail::integrity_page(state, data, requests); break;
    }
    return requests;
}

std::vector<Request> draw_workbench(const char* id, WorkbenchState& state, const WorkbenchData& data) {
    const cyui::ScopedID scope(id);
    std::vector<Request> requests;
    synchronize(state, data, active_track(data));
    // The running task comes first so that it stays reachable in a small host region.
    task_status(data, requests, true);
    if (cyui::beginToolbar("##commands")) command_bar(state, data, requests, false);
    cyui::endToolbar();
    page_switcher(state, data);
    cyui::space(4);
    for (auto& request : draw_page("page", state.page, state, data)) requests.push_back(std::move(request));
    return requests;
}

} // namespace cy::audio::ui
