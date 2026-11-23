// Plugins in the workspace: analysis tools, the listening chain, spectrogram regions and generic results.

#include "panels.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace cy::audio::ui {
namespace {

using detail::label;
using detail::tr;

constexpr const char* region_plugin = "cy.spectral_region";
constexpr const char* measure_plugin = "cy.region_measure";

std::string text(std::string_view english) {
    return english.empty() ? std::string{} : tr(std::string(english).c_str());
}

std::string upper(std::string value) {
    return detail::upper_text(std::move(value));
}

const PluginDescriptor* descriptor_of(const WorkbenchData& data, std::string_view id) {
    if (!data.plugins) return nullptr;
    const auto* entry = data.plugins->find(id);
    return entry ? &entry->plugin->descriptor() : nullptr;
}

std::vector<const PluginEntry*> sorted(const WorkbenchData& data, PluginKind kind) {
    std::vector<const PluginEntry*> result;
    if (!data.plugins) return result;
    for (const auto& entry : data.plugins->entries()) {
        if (entry.plugin->descriptor().kind == kind) result.push_back(&entry);
    }
    std::ranges::stable_sort(result, [](const PluginEntry* a, const PluginEntry* b) {
        const auto& x = a->plugin->descriptor();
        const auto& y = b->plugin->descriptor();
        return std::tie(x.category, x.label) < std::tie(y.category, y.label);
    });
    return result;
}

const char* category_icon(std::string_view category) {
    if (category == "Restoration") return cyui::icon::repair;
    if (category == "Filters") return cyui::icon::equalizer;
    if (category == "Isolation") return cyui::icon::crop;
    if (category == "Channels") return cyui::icon::headphone;
    if (category == "Authenticity") return cyui::icon::lock;
    if (category == "Acoustics") return cyui::icon::volume;
    if (category == "Speech") return cyui::icon::microphone;
    if (category == "Events") return cyui::icon::flag;
    if (category == "Measurement") return cyui::icon::ruler;
    if (category == "Structure") return cyui::icon::document;
    return cyui::icon::library;
}

const char* plugin_icon(const PluginDescriptor& descriptor) {
    return descriptor.icon.empty() ? category_icon(descriptor.category) : descriptor.icon.c_str();
}

PluginParameters& values_of(WorkbenchState& state, const PluginDescriptor& descriptor) {
    auto& values = state.plugin_values[descriptor.id];
    try {
        values = resolve_parameters(descriptor, values);
    } catch (const Error&) {
        values = resolve_parameters(descriptor);
    }
    return values;
}

std::string format_value(double value, const std::string& unit) {
    if (!std::isfinite(value)) return detail::absent;
    char buffer[64];
    const auto magnitude = std::abs(value);
    if (magnitude != 0 && (magnitude >= 1e6 || magnitude < 1e-3)) std::snprintf(buffer, sizeof buffer, "%.4g", value);
    else if (magnitude >= 100) std::snprintf(buffer, sizeof buffer, "%.1f", value);
    else std::snprintf(buffer, sizeof buffer, "%.3g", value);
    return unit.empty() ? std::string(buffer) : std::string(buffer) + " " + unit;
}

// One parameter control. Returns true when the value changed.
bool edit_parameter(const PluginParameter& parameter, PluginParameters& values) {
    const cyui::ScopedID id(parameter.id.c_str());
    auto name = text(parameter.label);
    if (!parameter.unit.empty() && parameter.kind != ParameterKind::boolean) name += " (" + parameter.unit + ")";
    const auto help = text(parameter.help);
    cyui::property(name.c_str(), help.empty() ? nullptr : help.c_str());
    auto& value = values.values[parameter.id];
    bool changed = false;
    switch (parameter.kind) {
    case ParameterKind::boolean: {
        bool flag = std::holds_alternative<bool>(value) ? std::get<bool>(value) : parameter.default_number != 0;
        if (cyui::toggleSwitch("##value", &flag)) {
            value = flag;
            changed = true;
        }
        break;
    }
    case ParameterKind::choice: {
        const auto current = std::holds_alternative<std::string>(value) ? std::get<std::string>(value) : parameter.default_choice;
        const auto selected = std::ranges::find(parameter.choices, current, &PluginChoice::id);
        const auto preview = selected == parameter.choices.end() ? current : text(selected->label);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##value", preview.c_str())) {
            for (const auto& option : parameter.choices) {
                if (ImGui::Selectable((text(option.label) + "###" + option.id).c_str(), option.id == current)) {
                    value = option.id;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        break;
    }
    case ParameterKind::integer: {
        int number = static_cast<int>(std::lround(std::holds_alternative<double>(value) ? std::get<double>(value) : parameter.default_number));
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderInt("##value", &number, static_cast<int>(parameter.minimum), static_cast<int>(parameter.maximum), "%d",
                ImGuiSliderFlags_AlwaysClamp)) {
            value = static_cast<double>(number);
            changed = true;
        }
        break;
    }
    case ParameterKind::number: {
        double number = std::holds_alternative<double>(value) ? std::get<double>(value) : parameter.default_number;
        ImGui::SetNextItemWidth(-1);
        const bool logarithmic = parameter.minimum >= 0 && parameter.maximum > 50 * std::max(parameter.minimum, 1.0);
        const auto span = parameter.maximum - parameter.minimum;
        const char* format = span >= 100 ? "%.0f" : span >= 5 ? "%.1f" : "%.3f";
        ImGuiSliderFlags flags = ImGuiSliderFlags_AlwaysClamp;
        if (logarithmic) flags |= ImGuiSliderFlags_Logarithmic;
        if (ImGui::SliderScalar("##value", ImGuiDataType_Double, &number, &parameter.minimum, &parameter.maximum, format, flags)) {
            value = std::clamp(number, parameter.minimum, parameter.maximum);
            changed = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) cyui::tooltip(tr("Ctrl+click to type a value").c_str());
        break;
    }
    }
    return changed;
}

void edit_parameters(const PluginDescriptor& descriptor, PluginParameters& values) {
    if (descriptor.parameters.empty()) return;
    if (cyui::beginProperties("##plugin-parameters", 118)) {
        for (const auto& parameter : descriptor.parameters) edit_parameter(parameter, values);
        cyui::endProperties();
    }
    if (cyui::linkText(label("Restore the default values").c_str())) values = resolve_parameters(descriptor);
}

AnalysisRequest selection_request(const WorkbenchState& state, const WorkbenchData& data) {
    AnalysisRequest request;
    request.tool = Tool::signal_preview;
    request.stream_index = data.stream_index;
    if (state.use_range && state.frames.end > state.frames.begin) request.frames = state.frames;
    request.channel = state.channel;
    request.fourier = state.fourier;
    if (state.use_band) request.band = state.band;
    return request;
}

std::optional<FrameRange> regions_span(std::span<const TimeFrequencyRegion> regions) {
    if (regions.empty()) return {};
    FrameRange span = regions.front().frames;
    for (const auto& region : regions) {
        span.begin = std::min(span.begin, region.frames.begin);
        span.end = std::max(span.end, region.frames.end);
    }
    return span;
}

std::optional<PluginReference> noise_reference(const WorkbenchState& state, const WorkbenchData& data) {
    if (!state.noise_sample || !data.source) return {};
    return PluginReference{data.source->sha256, data.stream_index, state.noise_sample, state.channel};
}

// Fills the inputs a step takes from the workspace: band, regions and noise sample.
PluginRun resolved_run(PluginRun run, const PluginDescriptor& descriptor, const WorkbenchState& state, const WorkbenchData& data) {
    run.band = descriptor.uses_band && state.use_band ? std::optional{state.band} : std::nullopt;
    run.regions = descriptor.uses_regions ? state.signal.regions : std::vector<TimeFrequencyRegion>{};
    if (descriptor.reference == PluginReferenceKind::noise_sample) run.reference = noise_reference(state, data);
    else run.reference.reset();
    return run;
}

bool needs_recording(const PluginDescriptor& descriptor) {
    return descriptor.reference == PluginReferenceKind::recording;
}

std::string region_text(const TimeFrequencyRegion& region, int rate) {
    return detail::range_text(region.frames, rate) + " · " + detail::hz(region.band.low_hz) + " – " + detail::hz(region.band.high_hz);
}

void reference_row(const PluginDescriptor& descriptor, WorkbenchState& state, const WorkbenchData& data,
    std::vector<Request>& requests) {
    if (descriptor.reference == PluginReferenceKind::none) return;
    const auto what = text(descriptor.reference_label.empty() ? std::string("Reference") : descriptor.reference_label);
    if (descriptor.reference == PluginReferenceKind::recording) {
        detail::tool_input_row(ToolInput::plugin_reference, data, requests, descriptor.requires_reference);
        cyui::textFaint("%s", what.c_str());
        return;
    }
    cyui::property(tr("Noise sample").c_str(), what.c_str());
    const auto rate = data.source ? detail::sample_rate_of(*data.document, data.source->sha256, data.stream_index) : 0;
    if (state.noise_sample) {
        ImGui::TextUnformatted(detail::range_text(*state.noise_sample, rate).c_str());
        ImGui::SameLine();
        if (cyui::iconButton(cyui::icon::close, tr("Clear").c_str())) state.noise_sample.reset();
    } else {
        const cyui::ScopedDisabled disabled(!state.use_range);
        if (cyui::button(label("Use the selection").c_str(), cyui::Variant::outline, {-1, 0})) state.noise_sample = state.frames;
        if (!state.use_range) cyui::tooltip(tr("Select a passage that contains only the background noise.").c_str());
    }
}

struct Readiness {
    bool ok{true};
    std::string message;
};

Readiness check_inputs(const PluginDescriptor& descriptor, const WorkbenchState& state, const WorkbenchData& data) {
    if (descriptor.requires_band && !state.use_band) return {false, tr("Set a frequency band in the Selection tab.")};
    if (descriptor.requires_regions && state.signal.regions.empty()) {
        return {false, tr("Draw a region on the spectrogram (Shift+drag).")};
    }
    if (descriptor.requires_reference) {
        if (descriptor.reference == PluginReferenceKind::recording && (!data.inputs || data.inputs->plugin_reference.empty())) {
            return {false, tr("Choose the reference recording.")};
        }
        if (descriptor.reference == PluginReferenceKind::noise_sample && !state.noise_sample) {
            return {false, tr("Choose a noise sample.")};
        }
    }
    return {};
}

std::map<std::string, cyui::PlotState>& plot_states() {
    static thread_local std::map<std::string, cyui::PlotState> states;
    return states;
}

void draw_series(const std::string& key, const PluginSeries& series, double time_origin = 0) {
    std::vector<cyui::Point> points;
    points.reserve(series.x.size());
    double low = std::numeric_limits<double>::infinity();
    double high = -low;
    for (std::size_t i = 0; i < series.x.size() && i < series.y.size(); ++i) {
        points.push_back({series.x[i] - time_origin, series.y[i]});
        if (std::isfinite(series.y[i])) {
            low = std::min(low, series.y[i]);
            high = std::max(high, series.y[i]);
        }
    }
    if (points.empty() || !std::isfinite(low)) {
        cyui::textFaint("%s", tr("No values").c_str());
        return;
    }
    if (!(high > low)) {
        low -= 1;
        high += 1;
    }
    const auto margin = (high - low) * 0.08;
    auto& states = plot_states();
    auto [state, inserted] = states.try_emplace(key);
    if (inserted) {
        const auto first = points.front().x;
        const auto last = std::max(points.back().x, first + 1e-6);
        state->second = {{{first, last}, false}, {{low - margin, high + margin}, false}};
    }
    cyui::PlotSeries plot;
    plot.id = 1;
    const auto name = text(series.label);
    plot.label = name.c_str();
    plot.points = points;
    plot.style = series.display == SeriesDisplay::bars ? cyui::PlotStyle::bars : cyui::PlotStyle::line;
    plot.baseline = std::min(0.0, low);
    cyui::PlotOptions options;
    const auto x_unit = series.x_unit;
    const auto y_unit = series.y_unit;
    options.legend = false;
    options.formatX = [x_unit](double value) { return x_unit == "s" ? format_time(value) : format_value(value, x_unit); };
    options.formatY = [y_unit](double value) { return format_value(value, y_unit); };
    cyui::plot(("##series-" + key).c_str(), state->second, {&plot, 1}, {0, cyui::dp(190)}, options);
}

bool row_button(const char* icon, const char* tooltip_text) {
    const bool pressed = cyui::iconButton(icon, tooltip_text);
    return pressed;
}

} // namespace

namespace detail {

std::string plugin_text(std::string_view english) {
    return text(english);
}

void plugin_tool_rows(WorkbenchState& state, const WorkbenchData& data, const cyui::TextFilter& filter) {
    std::string category;
    for (const auto* entry : sorted(data, PluginKind::analyzer)) {
        const auto& descriptor = entry->plugin->descriptor();
        const auto name = text(descriptor.label);
        if (!filter.matches(name, descriptor.label + " " + text(descriptor.summary) + " " + text(descriptor.category) + " " + descriptor.id)) {
            continue;
        }
        if (descriptor.category != category) {
            category = descriptor.category;
            cyui::space(2);
            cyui::overline(upper(text(category.empty() ? std::string("Other") : category)).c_str());
        }
        const auto row = (cyui::iconsAvailable() ? std::string(plugin_icon(descriptor)) + "   " : std::string()) + name
            + (entry->origin.builtin ? "" : "  ·  " + tr("external")) + "###plugin-" + descriptor.id;
        if (ImGui::Selectable(row.c_str(), state.plugin == descriptor.id, ImGuiSelectableFlags_None)) state.plugin = descriptor.id;
        const auto summary = text(descriptor.summary);
        if (!summary.empty()) cyui::tooltip(summary.c_str());
    }
}

bool plugin_card(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests) {
    const auto* descriptor = descriptor_of(data, state.plugin);
    if (!descriptor || descriptor->kind != PluginKind::analyzer) {
        state.plugin.clear();
        return false;
    }
    const auto* entry = data.plugins->find(descriptor->id);
    auto& values = values_of(state, *descriptor);
    if (cyui::beginCard("##plugin-card", nullptr, 0, cyui::Tone::neutral)) {
        cyui::heading(text(descriptor->label).c_str(), 3);
        ImGui::PushTextWrapPos(0);
        cyui::textDim("%s", text(descriptor->summary).c_str());
        ImGui::PopTextWrapPos();
        if (!entry->origin.builtin) {
            cyui::textFaint("%s", (tr("External plugin") + " · " + detail::path_text(entry->origin.library.filename()) + " · "
                + descriptor->publisher).c_str());
        }
        cyui::space(4);
        if (cyui::beginProperties("##plugin-scope", 118)) {
            const auto rate = track.sample_rate;
            cyui::property(tr("Reads").c_str());
            std::string scope = descriptor->scope == PluginScope::file ? tr("The file structure")
                : descriptor->scope == PluginScope::whole_track || !state.use_range ? tr("The whole track")
                : detail::range_text(state.frames, rate);
            ImGui::PushTextWrapPos(0);
            ImGui::TextUnformatted(scope.c_str());
            ImGui::PopTextWrapPos();
            if (descriptor->scope != PluginScope::file) {
                cyui::property(tr("Channels").c_str());
                ImGui::TextUnformatted(descriptor->multichannel ? tr("All channels").c_str() : detail::channel_text(state.channel).c_str());
            }
            if (descriptor->uses_band) {
                cyui::property(tr("Band").c_str());
                if (state.use_band) ImGui::TextUnformatted((detail::hz(state.band.low_hz) + " – " + detail::hz(state.band.high_hz)).c_str());
                else cyui::textDim("%s", tr(descriptor->requires_band ? "Required" : "Whole spectrum").c_str());
            }
            if (descriptor->uses_regions) {
                cyui::property(tr("Regions").c_str(), tr("Time-frequency regions drawn on the spectrogram with Shift+drag.").c_str());
                const auto count = state.signal.regions.size();
                ImGui::TextUnformatted(count ? (std::to_string(count) + " " + tr(count == 1 ? "region" : "regions")).c_str()
                    : tr(descriptor->requires_regions ? "Required" : "None").c_str());
            }
            reference_row(*descriptor, state, data, requests);
            cyui::endProperties();
        }
        if (!descriptor->parameters.empty()) {
            cyui::space(2);
            cyui::sectionTitle(tr("Settings").c_str());
            edit_parameters(*descriptor, values);
        }
        const auto check = check_inputs(*descriptor, state, data);
        if (!check.message.empty()) cyui::callout(cyui::Tone::warning, check.message.c_str());
        if (descriptor->requires_band && !state.use_band && cyui::linkText(label("Set the band in the Selection tab").c_str())) {
            state.use_band = true;
            state.inspector_tab = 0;
        }
        cyui::space(4);
        const cyui::ScopedDisabled disabled(!check.ok || !data.source);
        const auto run_label = label(data.busy ? "Queue analysis" : "Run analysis", "run-plugin");
        if (cyui::iconTextButton(cyui::icon::play, run_label.c_str(), cyui::Variant::primary, {-1, 0})) {
            auto selection = selection_request(state, data);
            if (descriptor->scope != PluginScope::selection) selection.frames.reset();
            PluginRun run{descriptor->id, values, {}, {}, {}};
            run = resolved_run(std::move(run), *descriptor, state, data);
            requests.emplace_back(PluginAnalysis{std::move(selection), std::move(run), needs_recording(*descriptor)});
        }
        cyui::tooltip(tr("Ctrl+Enter").c_str());
    }
    cyui::endCard();
    return true;
}

std::optional<Request> plugin_request(const WorkbenchState& state, const WorkbenchData& data) {
    const auto* descriptor = descriptor_of(data, state.plugin);
    if (!descriptor || descriptor->kind != PluginKind::analyzer || !data.source || !check_inputs(*descriptor, state, data).ok) return {};
    auto selection = selection_request(state, data);
    if (descriptor->scope != PluginScope::selection) selection.frames.reset();
    const auto values = state.plugin_values.contains(descriptor->id) ? state.plugin_values.at(descriptor->id) : PluginParameters{};
    PluginRun run{descriptor->id, values, {}, {}, {}};
    return PluginAnalysis{std::move(selection), resolved_run(std::move(run), *descriptor, state, data), needs_recording(*descriptor)};
}

ListeningOptions resolved_listening(const WorkbenchState& state, const WorkbenchData& data) {
    auto listening = state.listening;
    for (auto& step : listening.chain) {
        if (const auto* descriptor = descriptor_of(data, step.run.plugin_id)) step.run = resolved_run(step.run, *descriptor, state, data);
    }
    std::erase_if(listening.chain, [&](const ChainStep& step) { return !step.enabled || !descriptor_of(data, step.run.plugin_id); });
    return listening;
}

void processing_chain(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests) {
    const auto processors = sorted(data, PluginKind::processor);
    if (processors.empty()) return;
    cyui::sectionTitle(tr("Processing").c_str());
    cyui::helpMarker(tr("Filters and isolation applied in order to what you hear. Use them to understand the recording; "
        "they never change the evidence.").c_str());
    auto& chain = state.listening.chain;
    std::optional<std::size_t> remove;
    std::optional<std::pair<std::size_t, std::size_t>> swap;
    for (std::size_t i = 0; i < chain.size(); ++i) {
        auto& step = chain[i];
        const auto* descriptor = descriptor_of(data, step.run.plugin_id);
        const cyui::ScopedID id(static_cast<int>(i));
        if (!descriptor) {
            cyui::textDim("%s", (tr("Plugin not installed") + ": " + step.run.plugin_id).c_str());
            ImGui::SameLine();
            if (row_button(cyui::icon::trash, tr("Remove").c_str())) remove = i;
            continue;
        }
        try {
            step.run.parameters = resolve_parameters(*descriptor, step.run.parameters);
        } catch (const Error&) {
            step.run.parameters = resolve_parameters(*descriptor);
        }
        cyui::toggleSwitch("##enabled", &step.enabled);
        ImGui::SameLine();
        const auto name = std::to_string(i + 1) + ". " + text(descriptor->label);
        const auto buttons = cyui::dp(84);
        ImGui::SetNextItemAllowOverlap();
        const bool open = ImGui::TreeNodeEx("##step", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", name.c_str());
        ImGui::SameLine(std::max(cyui::dp(60), ImGui::GetContentRegionMax().x - buttons));
        {
            const cyui::ScopedDisabled first(i == 0 || descriptor->multichannel);
            if (row_button(cyui::icon::chevronUp, tr("Move up").c_str())) swap = std::pair{i - 1, i};
        }
        ImGui::SameLine(0, cyui::dp(2));
        {
            const cyui::ScopedDisabled last(i + 1 >= chain.size());
            if (row_button(cyui::icon::chevronDown, tr("Move down").c_str())) swap = std::pair{i, i + 1};
        }
        ImGui::SameLine(0, cyui::dp(2));
        if (row_button(cyui::icon::trash, tr("Remove").c_str())) remove = i;
        if (open) {
            ImGui::PushTextWrapPos(0);
            cyui::textFaint("%s", text(descriptor->summary).c_str());
            ImGui::PopTextWrapPos();
            if (descriptor->uses_regions) {
                const auto count = state.signal.regions.size();
                cyui::textDim("%s", count ? (tr("Uses the regions drawn on the spectrogram") + " (" + std::to_string(count) + ")").c_str()
                    : tr("Draw a region on the spectrogram (Shift+drag).").c_str());
            }
            if (descriptor->uses_band) cyui::textDim("%s", tr(state.use_band ? "Uses the selected band" : "Uses the whole spectrum").c_str());
            if (descriptor->reference != PluginReferenceKind::none && cyui::beginProperties("##step-reference", 118)) {
                reference_row(*descriptor, state, data, requests);
                cyui::endProperties();
            }
            edit_parameters(*descriptor, step.run.parameters);
            ImGui::TreePop();
        }
    }
    if (remove) chain.erase(chain.begin() + static_cast<std::ptrdiff_t>(*remove));
    if (swap && swap->second < chain.size()) {
        const auto* moved = descriptor_of(data, chain[swap->second].run.plugin_id);
        if (!moved || !moved->multichannel) std::swap(chain[swap->first], chain[swap->second]);
    }

    // Add a processor.
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##add-processing", (std::string(cyui::iconsAvailable() ? cyui::icon::add : "+") + "  " + tr("Add processing…")).c_str(),
            ImGuiComboFlags_HeightLarge)) {
        std::string category;
        for (const auto* entry : processors) {
            const auto& descriptor = entry->plugin->descriptor();
            if (descriptor.category != category) {
                category = descriptor.category;
                cyui::overline(upper(text(category)).c_str());
            }
            const bool allowed = !descriptor.multichannel || std::ranges::none_of(chain, [&](const ChainStep& step) {
                const auto* other = descriptor_of(data, step.run.plugin_id);
                return other && other->multichannel;
            });
            const cyui::ScopedDisabled disabled(!allowed);
            if (ImGui::Selectable((text(descriptor.label) + "###add-" + descriptor.id).c_str())) {
                ChainStep step{{descriptor.id, resolve_parameters(descriptor), {}, {}, {}}, true};
                if (descriptor.multichannel) chain.insert(chain.begin(), std::move(step));
                else chain.push_back(std::move(step));
            }
            const auto summary = text(descriptor.summary);
            if (!summary.empty()) cyui::tooltip(summary.c_str());
        }
        ImGui::EndCombo();
    }
    if (!chain.empty()) {
        const auto listening = resolved_listening(state, data);
        const bool recording = std::ranges::any_of(listening.chain, [&](const ChainStep& step) {
            const auto* descriptor = descriptor_of(data, step.run.plugin_id);
            return descriptor && needs_recording(*descriptor);
        });
        const cyui::ScopedDisabled disabled(listening.chain.empty() || !state.use_range || !data.source);
        if (cyui::iconTextButton(cyui::icon::exportFile, label("Save the processed passage in the case").c_str(), cyui::Variant::outline, {-1, 0})) {
            std::vector<PluginRun> runs;
            for (const auto& step : listening.chain) runs.push_back(step.run);
            requests.emplace_back(ExportProcessed{selection_request(state, data), std::move(runs), recording});
        }
        if (!state.use_range) cyui::tooltip(tr("Select a passage first.").c_str());
        else cyui::tooltip(tr("Writes a mono WAV file next to the case and records how it was produced.").c_str());
    }
    static_cast<void>(track);
}

void region_section(WorkbenchState& state, const WorkbenchData& data, const AudioTrack& track, std::vector<Request>& requests) {
    auto& regions = state.signal.regions;
    const auto rate = track.sample_rate;
    cyui::sectionTitle(tr("Spectrogram regions").c_str());
    cyui::helpMarker(tr("Shift+drag on the spectrogram, or enable the region tool, to outline a sound in time and frequency. "
        "You can then listen to it alone, remove it, measure it or annotate it.").c_str());
    cyui::toggleSwitch(label("Region tool (drag on the spectrogram)").c_str(), &state.signal.region_tool);
    if (regions.empty()) {
        cyui::textFaint("%s", tr("No region drawn.").c_str());
        return;
    }
    std::optional<std::size_t> remove;
    for (std::size_t i = 0; i < regions.size(); ++i) {
        const cyui::ScopedID id(static_cast<int>(i));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted((std::to_string(i + 1) + ".  " + region_text(regions[i], rate)).c_str());
        ImGui::SameLine();
        if (row_button(cyui::icon::close, tr("Remove").c_str())) remove = i;
    }
    if (remove) regions.erase(regions.begin() + static_cast<std::ptrdiff_t>(*remove));
    if (regions.empty()) return;
    const auto span = *regions_span(regions);
    const bool isolation = descriptor_of(data, region_plugin) != nullptr;
    const bool measure = descriptor_of(data, measure_plugin) != nullptr;
    const auto selection_for = [&] {
        auto request = selection_request(state, data);
        if (!request.frames) request.frames = FrameRange{span.begin, span.end};
        request.band.reset();
        return request;
    };
    const auto audition = [&](const char* mode) {
        auto listening = resolved_listening(state, data);
        PluginRun run{region_plugin, {}, {}, regions, {}};
        run.parameters.values["mode"] = std::string(mode);
        if (const auto* descriptor = descriptor_of(data, region_plugin)) run.parameters = resolve_parameters(*descriptor, run.parameters);
        listening.chain.insert(listening.chain.begin(), ChainStep{std::move(run), true});
        requests.emplace_back(Audition{selection_for(), std::move(listening)});
    };
    const bool can_play = data.playback_available && !data.busy && isolation;
    {
        const cyui::ScopedDisabled disabled(!can_play);
        if (cyui::iconTextButton(cyui::icon::headphone, label("Listen to the regions only").c_str(), cyui::Variant::secondary, {-1, 0})) {
            audition("keep");
        }
        if (cyui::iconTextButton(cyui::icon::remove, label("Listen without the regions").c_str(), cyui::Variant::secondary, {-1, 0})) {
            audition("remove");
        }
    }
    {
        const cyui::ScopedDisabled disabled(!data.source || !measure);
        if (cyui::iconTextButton(cyui::icon::ruler, label("Measure the regions").c_str(), cyui::Variant::outline, {-1, 0})) {
            auto selection = selection_for();
            selection.frames = FrameRange{span.begin, span.end};
            PluginRun run{measure_plugin, {}, regions.front().band, regions, {}};
            if (const auto* descriptor = descriptor_of(data, measure_plugin)) run.parameters = values_of(state, *descriptor);
            requests.emplace_back(PluginAnalysis{std::move(selection), std::move(run), false});
        }
    }
    {
        const cyui::ScopedDisabled disabled(!data.source || !isolation);
        if (cyui::iconTextButton(cyui::icon::exportFile, label("Save the isolated sound in the case").c_str(), cyui::Variant::outline, {-1, 0})) {
            auto selection = selection_for();
            selection.frames = FrameRange{span.begin, span.end};
            PluginRun run{region_plugin, {}, {}, regions, {}};
            run.parameters.values["mode"] = std::string("keep");
            requests.emplace_back(ExportProcessed{std::move(selection), {std::move(run)}, false});
        }
    }
    {
        const cyui::ScopedDisabled disabled(!data.source || data.busy);
        if (cyui::iconTextButton(cyui::icon::tag, label("Annotate the first region").c_str(), cyui::Variant::outline, {-1, 0})) {
            Annotation annotation;
            annotation.source_sha256 = data.source->sha256;
            annotation.stream_index = data.stream_index;
            annotation.frames = regions.front().frames;
            annotation.band = regions.front().band;
            annotation.channel = state.channel;
            annotation.label = tr("Spectrogram region");
            state.annotation = annotation;
            state.inspector_tab = 2;
        }
    }
    if (cyui::linkText(label("Use the first region as the noise sample").c_str())) state.noise_sample = regions.front().frames;
    ImGui::SameLine();
    if (cyui::linkText(label("Clear the regions").c_str())) regions.clear();
}

std::vector<TrackOverlay> overlay_tracks(const WorkbenchState& state, const WorkbenchData& data) {
    std::vector<TrackOverlay> tracks;
    if (state.overlay_result.empty() || !data.document || !data.source) return tracks;
    const auto record = std::ranges::find(data.document->plugin_analyses, state.overlay_result, &RecordedPluginAnalysis::id);
    if (record == data.document->plugin_analyses.end() || record->slice.source_sha256 != data.source->sha256
        || record->slice.stream_index != data.stream_index) {
        return tracks;
    }
    for (const auto& series : record->result.series) {
        if (series.display != SeriesDisplay::track) continue;
        auto& track = tracks.emplace_back();
        track.label = text(series.label);
        track.points.reserve(series.x.size());
        for (std::size_t i = 0; i < series.x.size() && i < series.y.size(); ++i) track.points.push_back({series.x[i], series.y[i]});
    }
    return tracks;
}

void plugin_result_detail(const CaseDocument& document, const RecordedPluginAnalysis& record, DetailContext context) {
    const auto rate = sample_rate_of(document, record.slice.source_sha256, record.slice.stream_index);
    const auto& result = record.result;
    const bool interactive = context.state && context.data && context.requests && context.data->source
        && context.data->source->sha256 == record.slice.source_sha256;
    if (!result.summary.empty()) {
        ImGui::PushTextWrapPos(0);
        cyui::heading(text(result.summary).c_str(), 4);
        ImGui::PopTextWrapPos();
    }
    if (!result.metrics.empty() && cyui::beginProperties("##plugin-metrics", 170)) {
        for (const auto& metric : result.metrics) {
            cyui::property(text(metric.label.empty() ? metric.id : metric.label).c_str());
            ImGui::TextUnformatted(format_value(metric.value, metric.unit).c_str());
        }
        cyui::endProperties();
    }
    const bool has_tracks = std::ranges::any_of(result.series, [](const PluginSeries& series) { return series.display == SeriesDisplay::track; });
    if (has_tracks && interactive) {
        const bool shown = context.state->overlay_result == record.id;
        if (cyui::iconTextButton(cyui::icon::view, label(shown ? "Hide the curves on the spectrogram" : "Show the curves on the spectrogram").c_str(),
                cyui::Variant::outline)) {
            context.state->overlay_result = shown ? std::string{} : record.id;
        }
    }
    if (!result.events.empty()) {
        cyui::sectionTitle((tr("Events") + " (" + std::to_string(result.events.size()) + ")").c_str());
        constexpr auto flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable
            | ImGuiTableFlags_SizingStretchProp;
        const auto rows = static_cast<float>(result.events.size());
        const auto height = std::min(cyui::dp(260), ImGui::GetFrameHeightWithSpacing() * (rows + 1.5F));
        if (ImGui::BeginTable("##plugin-events", interactive ? 5 : 4, flags, {0, height})) {
            ImGui::TableSetupColumn(tr("Start").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(84));
            ImGui::TableSetupColumn(tr("End").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(84));
            ImGui::TableSetupColumn(tr("Event").c_str());
            ImGui::TableSetupColumn(tr("Detail").c_str());
            if (interactive) ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, cyui::dp(30));
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(result.events.size()));
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const auto& event = result.events[static_cast<std::size_t>(i)];
                    const cyui::ScopedID row(i);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(format_frames_as_time(event.frames.begin, rate).c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(format_frames_as_time(event.frames.end, rate).c_str());
                    ImGui::TableNextColumn();
                    auto name = text(event.label.empty() ? event.kind : event.label);
                    if (event.related) name += "  ← " + format_frames_as_time(event.related->begin, rate);
                    const auto tone = event.severity == EventSeverity::warning ? cyui::Tone::warning
                        : event.severity == EventSeverity::info ? cyui::Tone::neutral : cyui::Tone::info;
                    if (tone == cyui::Tone::neutral) ImGui::TextUnformatted(name.c_str());
                    else cyui::textColoured(cyui::toneColour(tone), "%s", name.c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(event.detail.c_str());
                    if (event.detail.size() > 24 && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", event.detail.c_str());
                    if (interactive) {
                        ImGui::TableNextColumn();
                        if (cyui::iconButton(cyui::icon::forward, tr("Show in signal").c_str())) {
                            const auto end = std::max(event.frames.end, event.frames.begin + 1);
                            focus_range(*context.state, *context.data, {event.frames.begin, end}, *context.requests);
                        }
                    }
                }
            }
            ImGui::EndTable();
        }
    }
    for (std::size_t i = 0; i < result.series.size(); ++i) {
        const auto& series = result.series[i];
        cyui::sectionTitle(text(series.label.empty() ? series.id : series.label).c_str());
        draw_series(record.id + "/" + series.id, series);
    }
    for (const auto& table : result.tables) {
        if (!cyui::beginSection((text(table.label.empty() ? table.id : table.label) + "###table-" + table.id).c_str(), false)) continue;
        constexpr auto flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable
            | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollX;
        const auto columns = static_cast<int>(std::clamp<std::size_t>(table.columns.size(), 1, 32));
        const auto height = std::min(cyui::dp(300), ImGui::GetFrameHeightWithSpacing() * (static_cast<float>(table.rows.size()) + 1.5F));
        if (ImGui::BeginTable(("##table-" + table.id).c_str(), columns, flags, {0, height})) {
            for (int c = 0; c < columns; ++c) {
                ImGui::TableSetupColumn(c < static_cast<int>(table.columns.size()) ? text(table.columns[static_cast<std::size_t>(c)]).c_str() : "");
            }
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(table.rows.size()));
            while (clipper.Step()) {
                for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                    ImGui::TableNextRow();
                    const auto& row = table.rows[static_cast<std::size_t>(r)];
                    for (int c = 0; c < columns; ++c) {
                        ImGui::TableNextColumn();
                        if (c < static_cast<int>(row.size())) ImGui::TextUnformatted(row[static_cast<std::size_t>(c)].c_str());
                    }
                }
            }
            ImGui::EndTable();
        }
        cyui::endSection();
    }
    if (!result.notes.empty()) {
        cyui::space(4);
        ImGui::PushTextWrapPos(0);
        for (const auto& note : result.notes) cyui::textFaint("%s", text(note).c_str());
        ImGui::PopTextWrapPos();
    }
    if (cyui::beginSection(label("How it was measured", "plugin-method").c_str(), false)) {
        if (cyui::beginProperties("##plugin-method", 130)) {
            field("Plugin", text(record.plugin_label.empty() ? record.plugin_id : record.plugin_label));
            field_mono("Identifier", record.plugin_id + " " + record.plugin_version);
            field("Origin", record.plugin_sha256 ? tr("External library") : tr("Built-in"));
            if (record.plugin_sha256) field_mono("Library SHA-256", *record.plugin_sha256);
            if (record.slice.frames.end > record.slice.frames.begin) time_field("Range", record.slice.frames, rate);
            if (record.band) field("Band", detail::hz(record.band->low_hz) + " – " + detail::hz(record.band->high_hz));
            if (!record.regions.empty()) field("Regions", std::to_string(record.regions.size()));
            if (record.reference) field_mono("Reference", short_hash(record.reference->source_sha256));
            for (const auto& [id, value] : record.parameters.values) {
                std::string shown;
                std::visit([&](const auto& item) {
                    using T = std::decay_t<decltype(item)>;
                    if constexpr (std::is_same_v<T, std::string>) shown = item;
                    else if constexpr (std::is_same_v<T, bool>) shown = tr(item ? "On" : "Off");
                    else shown = format_value(item, {});
                }, value);
                field_mono(id.c_str(), shown);
            }
            cyui::endProperties();
        }
        cyui::endSection();
    }
}

void processed_detail(const CaseDocument& document, const RecordedProcessedExcerpt& record, DetailContext context) {
    static_cast<void>(document);
    static_cast<void>(context);
    ImGui::PushTextWrapPos(0);
    cyui::textDim("%s", tr("A listening aid derived from the evidence and saved with the case. It is not the evidence.").c_str());
    ImGui::PopTextWrapPos();
    if (cyui::beginProperties("##processed", 130)) {
        field("File", path_text(record.relative_path));
        time_field("Range", record.slice.frames, record.sample_rate);
        field("Sample rate (Hz)", std::to_string(record.sample_rate));
        field_mono("SHA-256", record.sha256);
        cyui::endProperties();
    }
    cyui::sectionTitle(tr("Processing chain").c_str());
    for (std::size_t i = 0; i < record.chain.size(); ++i) {
        const auto& step = record.chain[i];
        ImGui::TextUnformatted((std::to_string(i + 1) + ". " + text(step.plugin_label.empty() ? step.plugin_id : step.plugin_label)
            + "  (" + step.plugin_id + " " + step.plugin_version + ")").c_str());
        std::string parameters;
        for (const auto& [id, value] : step.parameters.values) {
            if (!parameters.empty()) parameters += ", ";
            parameters += id + " = ";
            std::visit([&](const auto& item) {
                using T = std::decay_t<decltype(item)>;
                if constexpr (std::is_same_v<T, std::string>) parameters += item;
                else if constexpr (std::is_same_v<T, bool>) parameters += item ? "on" : "off";
                else parameters += format_value(item, {});
            }, value);
        }
        if (!step.regions.empty()) parameters += (parameters.empty() ? "" : ", ") + std::to_string(step.regions.size()) + " " + tr("regions");
        if (!parameters.empty()) {
            ImGui::PushTextWrapPos(0);
            cyui::textFaint("%s", parameters.c_str());
            ImGui::PopTextWrapPos();
        }
    }
}

} // namespace detail

} // namespace cy::audio::ui
