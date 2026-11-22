#include "panels.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace cy::audio::ui {
namespace {

using detail::display;
using detail::tool_label;

const AudioTrack* active_track(const WorkbenchData& data) {
    if (!data.source) return nullptr;
    const auto& tracks = data.source->media.audio_tracks;
    const auto track = std::ranges::find(tracks, data.stream_index, &AudioTrack::stream_index);
    return track == tracks.end() ? nullptr : &*track;
}

bool uses_fft(Tool tool) {
    return tool == Tool::signal_preview || tool == Tool::spectral_peaks || tool == Tool::welch;
}

bool uses_band(Tool tool) {
    return tool == Tool::spectral_peaks || tool == Tool::filtered_excerpt;
}

bool whole_file(Tool tool) {
    return tool == Tool::container_encoding || tool == Tool::c2pa;
}

bool band_valid(const FrequencyBand& band, const AudioTrack& track) {
    return std::isfinite(band.low_hz) && std::isfinite(band.high_hz)
        && band.low_hz >= 0 && band.high_hz > band.low_hz && band.high_hz <= track.sample_rate / 2.0;
}

void synchronize(WorkbenchState& state, const WorkbenchData& data, const AudioTrack* track) {
    const auto end = data.frame_count.value_or(data.signal ? data.signal->coverage.end : 0);
    if (state.source_revision == data.source_revision) {
        if (!state.frames.end && !state.use_range) state.frames.end = end;
        return;
    }
    state.source_revision = data.source_revision;
    state.frames = {0, end};
    state.use_range = false;
    state.use_band = false;
    state.band = {0, track && track->sample_rate > 0 ? track->sample_rate / 2.0 : 0.0};
    state.channel = {};
    state.signal = {};
    state.annotation.reset();
}

void request_menu(const char* label, FileAction action, std::vector<Request>& requests, bool enabled = true) {
    if (ImGui::MenuItem(detail::label(label).c_str(), nullptr, false, enabled)) requests.emplace_back(action);
}

void header(const WorkbenchData& data, std::vector<Request>& requests) {
    const auto title = data.source ? detail::path_text(data.source->path.filename()) : detail::tr("Audio investigation");
    cyui::panelHeader(title.c_str());
    const auto open = detail::label("Open audio");
    if (data.source ? cyui::button(open.c_str()) : cyui::primaryButton(open.c_str())) {
        requests.emplace_back(FileAction::open_audio);
    }
    ImGui::SameLine();
    if (cyui::button(detail::label("Case actions").c_str())) ImGui::OpenPopup("##case-actions");
    if (ImGui::BeginPopup("##case-actions")) {
        request_menu("Open case", FileAction::open_case, requests);
        request_menu("Save case", FileAction::save_case, requests, data.document && !data.busy);
        request_menu("Replay case", FileAction::replay_case, requests, data.document && !data.busy);
        request_menu("Export HTML report", FileAction::export_html, requests, data.document && !data.busy);
        request_menu("Export replay JSON", FileAction::export_json, requests, data.replay && !data.busy);
        if (data.document && !data.document->sources.empty()
            && ImGui::BeginMenu(detail::label("Select source").c_str(), !data.busy)) {
            for (const auto& source : data.document->sources) {
                const cyui::ScopedID source_id(source.sha256.c_str());
                const bool selected = data.source && data.source->sha256 == source.sha256;
                if (ImGui::MenuItem(detail::path_text(source.path).c_str(), nullptr, selected)) {
                    requests.emplace_back(SelectSource{source.sha256});
                }
            }
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }
    if (data.busy) {
        ImGui::SameLine();
        if (cyui::button(detail::label("Cancel task").c_str())) requests.emplace_back(FileAction::cancel_task);
        detail::progress(data.progress);
    }
    if (!data.error.empty()) {
        const std::string error(data.error);
        cyui::callout(cyui::Tone::error, error.c_str());
    }
}

void select_channel(ChannelSelection& selection, int channels) {
    const char* modes[]{"Single channel", "Mix to mono", "Channel difference"};
    auto mode = static_cast<std::size_t>(selection.mode);
    if (mode >= std::size(modes) || (mode == 2 && channels < 2)) mode = 0;
    selection.mode = static_cast<ChannelMode>(mode);
    cyui::property(detail::tr("Channel mode").c_str());
    if (ImGui::BeginCombo("##channel-mode", detail::tr(modes[mode]).c_str())) {
        for (std::size_t i = 0; i < (channels > 1 ? std::size(modes) : 2); ++i) {
            if (ImGui::Selectable(detail::label(modes[i]).c_str(), mode == i)) {
                selection.mode = static_cast<ChannelMode>(i);
            }
        }
        ImGui::EndCombo();
    }
    if (selection.mode == ChannelMode::average || channels < 1) return;
    cyui::property(detail::tr("Channel").c_str());
    int a = std::clamp(selection.channel, 0, channels - 1) + 1;
    ImGui::SliderInt("##channel", &a, 1, channels, "%d", ImGuiSliderFlags_AlwaysClamp);
    selection.channel = a - 1;
    if (selection.mode == ChannelMode::difference) {
        cyui::property(detail::tr("Subtract channel").c_str());
        int b = std::clamp(selection.other_channel, 0, channels - 1) + 1;
        ImGui::SliderInt("##subtract-channel", &b, 1, channels, "%d", ImGuiSliderFlags_AlwaysClamp);
        selection.other_channel = b - 1;
    }
}

void edit_frames(FrameRange& frames) {
    cyui::property(detail::tr("First frame").c_str());
    ImGui::InputScalar("##first-frame", ImGuiDataType_U64, &frames.begin);
    cyui::property(detail::tr("End frame (exclusive)").c_str());
    ImGui::InputScalar("##end-frame", ImGuiDataType_U64, &frames.end);
}

void edit_band(FrequencyBand& band) {
    cyui::property(detail::tr("Low frequency (Hz)").c_str());
    ImGui::InputDouble("##low-hz", &band.low_hz, 0, 0, "%.3f");
    cyui::property(detail::tr("High frequency (Hz)").c_str());
    ImGui::InputDouble("##high-hz", &band.high_hz, 0, 0, "%.3f");
}

void edit_fourier(FourierOptions& fourier) {
    cyui::property(detail::tr("FFT size").c_str());
    std::uint64_t window = fourier.window_size;
    if (ImGui::InputScalar("##fft-size", ImGuiDataType_U64, &window)) {
        fourier.window_size = static_cast<std::size_t>(std::min<std::uint64_t>(window, std::numeric_limits<std::size_t>::max()));
    }
    cyui::property(detail::tr("Hop (frames)").c_str());
    std::uint64_t hop = fourier.hop_size;
    if (ImGui::InputScalar("##fft-hop", ImGuiDataType_U64, &hop)) {
        fourier.hop_size = static_cast<std::size_t>(std::min<std::uint64_t>(hop, std::numeric_limits<std::size_t>::max()));
    }
    constexpr std::array windows{"Rectangular", "Hann", "Hamming", "Blackman"};
    const auto current = static_cast<std::size_t>(fourier.window);
    cyui::property(detail::tr("Window").c_str());
    if (ImGui::BeginCombo("##fft-window", detail::tr(current < windows.size() ? windows[current] : "Unavailable").c_str())) {
        for (std::size_t i = 0; i < windows.size(); ++i) {
            if (ImGui::Selectable(detail::label(windows[i]).c_str(), i == current)) fourier.window = static_cast<Window>(i);
        }
        ImGui::EndCombo();
    }
}

void controls(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests) {
    cyui::sectionTitle(detail::tr("Analysis").c_str());
    if (!data.tools.empty() && std::ranges::find(data.tools, state.tool) == data.tools.end()) state.tool = data.tools.front();
    if (cyui::beginProperties("##analysis-options")) {
        cyui::property(detail::tr("Audio stream").c_str());
        const auto active_stream = std::to_string(track.stream_index) + " · " + track.codec;
        if (ImGui::BeginCombo("##audio-stream", active_stream.c_str())) {
            for (const auto& option : data.source->media.audio_tracks) {
                const cyui::ScopedID id(option.stream_index);
                const auto label = std::to_string(option.stream_index) + " · " + option.codec;
                if (ImGui::Selectable(label.c_str(), option.stream_index == track.stream_index, ImGuiSelectableFlags_None)
                    && option.stream_index != track.stream_index) requests.emplace_back(SelectStream{option.stream_index});
            }
            ImGui::EndCombo();
        }
        select_channel(state.channel, track.channels);
        cyui::property(detail::tr("Use frame range").c_str());
        ImGui::Checkbox("##use-frame-range", &state.use_range);
        if (state.use_range) edit_frames(state.frames);
        cyui::property(detail::tr("Tool").c_str());
        if (ImGui::BeginCombo("##tool", detail::tr(data.tools.empty() ? "Unavailable" : tool_label(state.tool)).c_str())) {
            for (const auto tool : data.tools) {
                if (ImGui::Selectable(detail::label(tool_label(tool)).c_str(), state.tool == tool)) state.tool = tool;
            }
            ImGui::EndCombo();
        }
        if (uses_fft(state.tool)) edit_fourier(state.fourier);
        cyui::property(detail::tr("Use frequency band").c_str());
        ImGui::Checkbox("##use-band", &state.use_band);
        if (state.use_band || state.tool == Tool::filtered_excerpt) edit_band(state.band);
        cyui::endProperties();
    }
    const auto frames = state.use_range ? std::optional{state.frames} : std::nullopt;
    const bool valid_frames = !frames || (frames->begin < frames->end && (!data.frame_count || frames->end <= *data.frame_count));
    const bool valid_channels = track.channels > 0 && (state.channel.mode != ChannelMode::difference
        || state.channel.channel != state.channel.other_channel);
    const bool valid_band = band_valid(state.band, track);
    const bool valid_fft = state.fourier.window_size >= 8 && state.fourier.window_size <= (1U << 20)
        && std::has_single_bit(state.fourier.window_size) && state.fourier.hop_size > 0
        && state.fourier.hop_size <= state.fourier.window_size;
    const bool request_band = state.tool == Tool::filtered_excerpt || (state.use_band && uses_band(state.tool));
    const bool valid = valid_frames && valid_channels && (!uses_fft(state.tool) || valid_fft) && (!request_band || valid_band);
    if (whole_file(state.tool)) cyui::textDim("%s", detail::tr("This tool reads the whole file.").c_str());
    else if (!valid) cyui::callout(cyui::Tone::warning, detail::tr("Check the range, channels, FFT or frequency band.").c_str());

    AnalysisRequest request{state.tool, track.stream_index, whole_file(state.tool) ? std::nullopt : frames, state.channel, state.fourier,
        request_band ? std::optional{state.band} : std::nullopt};
    if (state.tool == Tool::welch) request.fourier.scale = SpectralScale::power_density;
    {
        const cyui::ScopedDisabled disabled(data.busy || (!valid && !whole_file(state.tool)) || data.tools.empty());
        if (cyui::primaryButton(detail::label("Run analysis").c_str())) requests.emplace_back(request);
    }
    if (data.playback_available) {
        const cyui::ScopedDisabled disabled(!valid_frames || !valid_channels || (state.use_band && !valid_band));
        const auto label = detail::label(state.use_band ? "Listen to band" : "Play selection");
        request.tool = state.use_band ? Tool::filtered_excerpt : Tool::signal_preview;
        request.frames = frames;
        request.band = state.use_band ? std::optional{state.band} : std::nullopt;
        if (cyui::button(label.c_str())) requests.emplace_back(Audition{request});
    }
}

void draw_signal_area(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track,
    std::vector<Request>& requests) {
    cyui::textDim("%s  ·  %d Hz  ·  %d %s", track.codec.c_str(), track.sample_rate, track.channels, detail::tr("channels").c_str());
    if (!data.signal) {
        cyui::emptyState(detail::tr("No signal preview").c_str(),
            detail::tr("Run Signal preview for the selected range.").c_str(), cyui::icon::audio);
        return;
    }
    const auto result = draw_signal("signal", state.signal, *data.signal, data.playhead);
    if (result.seek) requests.emplace_back(Seek{track.stream_index, *result.seek});
    if (result.selection && result.selection->begin < result.selection->end) {
        state.frames = *result.selection;
        state.use_range = true;
    }
}

int resize_string(ImGuiInputTextCallbackData* data) {
    auto& text = *static_cast<std::string*>(data->UserData);
    text.resize(static_cast<std::size_t>(data->BufTextLen));
    data->Buf = text.data();
    return 0;
}

void edit_annotation(Annotation& annotation, const AudioTrack& track) {
    if (!cyui::beginProperties("##annotation-properties")) return;
    cyui::property(detail::tr("Label").c_str());
    ImGui::InputText("##label", annotation.label.data(), annotation.label.capacity() + 1,
        ImGuiInputTextFlags_CallbackResize, resize_string, &annotation.label);
    cyui::property(detail::tr("Note").c_str());
    ImGui::InputTextMultiline("##note", annotation.note.data(), annotation.note.capacity() + 1,
        cyui::dp(0, 85), ImGuiInputTextFlags_CallbackResize, resize_string, &annotation.note);
    edit_frames(annotation.frames);
    select_channel(annotation.channel, track.channels);
    cyui::property(detail::tr("Use frequency band").c_str());
    bool has_band = annotation.band.has_value();
    if (ImGui::Checkbox("##annotation-band", &has_band)) {
        if (has_band) annotation.band = FrequencyBand{0, track.sample_rate / 2.0};
        else annotation.band.reset();
    }
    if (annotation.band) edit_band(*annotation.band);
    cyui::endProperties();
}

void annotations(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests) {
    const auto& digest = data.source->sha256;
    {
        const cyui::ScopedDisabled disabled(digest.empty() || data.busy);
        if (cyui::button(detail::label("New annotation").c_str())) {
            const auto start = data.playhead.value_or(0);
            state.annotation = Annotation{{}, digest, track.stream_index, state.use_range ? state.frames : FrameRange{start, start},
                state.use_band ? std::optional{state.band} : std::nullopt, state.channel, {}, {}, {}};
        }
    }
    if (state.annotation) {
        auto& draft = *state.annotation;
        edit_annotation(draft, track);
        const bool valid = !draft.label.empty() && draft.frames.begin <= draft.frames.end
            && (!data.frame_count || draft.frames.end <= *data.frame_count) && (!draft.band || band_valid(*draft.band, track))
            && (draft.channel.mode != ChannelMode::difference || draft.channel.channel != draft.channel.other_channel);
        if (cyui::button(detail::label("Discard draft").c_str())) {
            state.annotation.reset();
        } else {
            ImGui::SameLine();
            const cyui::ScopedDisabled disabled(!valid || data.busy);
            if (cyui::primaryButton(detail::label("Save annotation").c_str())) {
                requests.emplace_back(SaveAnnotation{std::move(draft)});
                state.annotation.reset();
            }
        }
    }
    bool any = false;
    if (data.document) {
        for (const auto& annotation : data.document->annotations) {
            if (annotation.source_sha256 != digest || annotation.stream_index != track.stream_index) continue;
            any = true;
            const cyui::ScopedID id(annotation.id.c_str());
            const auto time = std::to_string(annotation.frames.begin) + "–" + std::to_string(annotation.frames.end);
            if (!ImGui::TreeNodeEx("##annotation", ImGuiTreeNodeFlags_SpanAvailWidth, "%s   ·   %s",
                    annotation.label.c_str(), time.c_str())) continue;
            display(annotation.note);
            if (cyui::beginProperties("##stored-annotation")) {
                detail::frame_field("Frame range", annotation.frames);
                detail::field("Channel mode", detail::tr(annotation.channel.mode == ChannelMode::single ? "Single channel"
                    : annotation.channel.mode == ChannelMode::difference ? "Channel difference" : "Mix to mono"));
                if (annotation.channel.mode != ChannelMode::average) {
                    detail::field("Channel", std::to_string(static_cast<long long>(annotation.channel.channel) + 1));
                }
                if (annotation.channel.mode == ChannelMode::difference) {
                    detail::field("Subtract channel", std::to_string(static_cast<long long>(annotation.channel.other_channel) + 1));
                }
                if (annotation.band) {
                    detail::field("Low frequency (Hz)", std::to_string(annotation.band->low_hz));
                    detail::field("High frequency (Hz)", std::to_string(annotation.band->high_hz));
                }
                cyui::endProperties();
            }
            if (cyui::button(detail::label("Go to annotation").c_str())) {
                requests.emplace_back(Seek{track.stream_index, annotation.frames.begin});
            }
            ImGui::SameLine();
            if (cyui::button(detail::label("Edit annotation").c_str())) state.annotation = annotation;
            ImGui::TreePop();
        }
    }
    if (!any && !state.annotation) cyui::emptyState(detail::tr("No annotations").c_str(),
        detail::tr("Select a range or seek to a point to annotate it.").c_str());
}

} // namespace

Progress Progress::snapshot(const OperationProgress& progress) {
    return {progress.stage, progress.unit, progress.completed, progress.total, std::string(progress.item)};
}

std::vector<Request> draw_workbench(const char* id, WorkbenchState& state, const WorkbenchData& data) {
    const cyui::ScopedID scope(id);
    std::vector<Request> requests;
    const auto* track = active_track(data);
    synchronize(state, data, track);
    header(data, requests);
    if (!ImGui::BeginTabBar("##workbench")) return requests;

    if (ImGui::BeginTabItem(detail::label("Signal").c_str())) {
        if (!track) {
            cyui::emptyState(detail::tr("No audio stream").c_str(), detail::tr("Open an audio file or a saved case.").c_str(), cyui::icon::audio);
        } else if (ImGui::GetContentRegionAvail().x >= cyui::dp(860)) {
            if (ImGui::BeginTable("##signal-layout", 2, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("##views", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("##controls", ImGuiTableColumnFlags_WidthFixed, cyui::dp(285));
                ImGui::TableNextColumn();
                draw_signal_area(state, data, *track, requests);
                ImGui::TableNextColumn();
                controls(state, data, *track, requests);
                ImGui::EndTable();
            }
        } else {
            controls(state, data, *track, requests);
            ImGui::Spacing();
            draw_signal_area(state, data, *track, requests);
        }
        ImGui::EndTabItem();
    }
    if (data.source && ImGui::BeginTabItem(detail::label("Source").c_str())) {
        draw_source("source", *data.source);
        ImGui::EndTabItem();
    }
    if (track && ImGui::BeginTabItem(detail::label("Annotations").c_str())) {
        annotations(state, data, *track, requests);
        ImGui::EndTabItem();
    }
    if (data.document && ImGui::BeginTabItem(detail::label("Results").c_str())) {
        draw_results("results", *data.document);
        ImGui::EndTabItem();
    }
    if (data.replay && ImGui::BeginTabItem(detail::label("Replay").c_str())) {
        draw_replay("replay", *data.replay);
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    return requests;
}

} // namespace cy::audio::ui
