#include "panels.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace cy::audio::ui {
namespace {

constexpr double display_floor = -160;
constexpr float spectrogram_legend_width = 76.0F;

double seconds(std::uint64_t frame, int rate) {
    return static_cast<double>(frame) / rate;
}

double level_db(double value, SpectralScale scale) {
    return std::isfinite(value) ? spectral_db(value, scale, display_floor)
                                : std::numeric_limits<double>::quiet_NaN();
}

const char* unit(SpectralScale scale) {
    return scale == SpectralScale::amplitude ? "dBFS" : "dBFS/Hz";
}

void require(bool condition, const char* message) {
    if (!condition) throw Error(ErrorCode::invalid_argument, message);
}

std::uint64_t frame_at(double time, const SignalDisplay& display, bool round_up) {
    const auto frame = static_cast<long double>(time) * display.sample_rate;
    if (!(frame > display.coverage.begin)) return display.coverage.begin;
    if (frame >= display.coverage.end) return display.coverage.end;
    const auto nearest = round_up ? std::ceil(frame) : std::floor(frame);
    return static_cast<std::uint64_t>(nearest);
}

std::string hz_label(double value) {
    char text[32];
    if (value >= 1000) std::snprintf(text, sizeof(text), "%.3g kHz", value / 1000);
    else std::snprintf(text, sizeof(text), "%.3g Hz", value);
    return text;
}

// A step of 1, 2 or 5 × 10^n seconds giving at least `minimum` seconds between ticks.
double nice_step(double minimum) {
    if (!(minimum > 0) || !std::isfinite(minimum)) return 1;
    const auto magnitude = std::pow(10.0, std::floor(std::log10(minimum)));
    for (const double factor : {1.0, 2.0, 5.0, 10.0}) {
        if (magnitude * factor >= minimum) return magnitude * factor;
    }
    return magnitude * 10;
}

std::string tick_text(double time, double step) {
    if (step >= 1) {
        const auto whole = static_cast<long long>(std::llround(time));
        char text[32];
        if (whole >= 3600) std::snprintf(text, sizeof(text), "%lld:%02lld:%02lld", whole / 3600, whole / 60 % 60, whole % 60);
        else std::snprintf(text, sizeof(text), "%02lld:%02lld", whole / 60, whole % 60);
        return text;
    }
    return format_time(time);
}

// Time ticks under a time view, aligned with the views above it.
void time_ruler(cyui::Range view, float width) {
    const auto height = ImGui::GetFontSize() + cyui::dp(6);
    const auto origin = ImGui::GetCursorScreenPos();
    ImGui::Dummy({width, height});
    if (!view.valid() || width <= 1) return;
    auto* list = ImGui::GetWindowDrawList();
    const auto& p = cyui::palette();
    const ImVec2 max{origin.x + width, origin.y + height};
    list->AddLine(origin, {max.x, origin.y}, p.line);
    const auto label_width = ImGui::CalcTextSize("00:00.000").x + cyui::dp(18);
    const auto step = nice_step(view.span() * label_width / width);
    list->PushClipRect(origin, max, true);
    for (auto t = std::ceil(view.min / step) * step; t <= view.max; t += step) {
        const auto x = origin.x + static_cast<float>((t - view.min) / view.span()) * width;
        list->AddLine({x, origin.y}, {x, origin.y + cyui::dp(4)}, p.lineStrong);
        const auto text = tick_text(t, step);
        list->AddText({x + cyui::dp(3), origin.y + cyui::dp(2)}, p.textDim, text.c_str());
    }
    list->PopClipRect();
}

float view_x(double time, cyui::Range view, float left, float width) {
    return left + static_cast<float>((time - view.min) / view.span()) * width;
}

// Annotations and findings above the waveform; returns a clicked marker.
std::optional<std::size_t> marker_lane(std::span<const Marker> markers, cyui::Range view, int rate, float width) {
    const auto height = cyui::dp(14);
    const auto origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##markers", {std::max(width, 1.0F), height});
    const bool hovered = ImGui::IsItemHovered();
    const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    if (!view.valid() || width <= 1 || rate <= 0) return {};
    auto* list = ImGui::GetWindowDrawList();
    const auto& p = cyui::palette();
    const ImVec2 max{origin.x + width, origin.y + height};
    list->AddRectFilled(origin, max, p.bg0);
    list->PushClipRect(origin, max, true);
    const auto mouse = ImGui::GetIO().MousePos.x;
    std::optional<std::size_t> under;
    for (std::size_t i = 0; i < markers.size(); ++i) {
        const auto& marker = markers[i];
        auto x0 = view_x(seconds(marker.frames.begin, rate), view, origin.x, width);
        auto x1 = view_x(seconds(marker.frames.end, rate), view, origin.x, width);
        if (x1 < origin.x - 4 || x0 > max.x + 4) continue;
        if (x1 - x0 < cyui::dp(3)) {
            const auto centre = (x0 + x1) / 2;
            x0 = centre - cyui::dp(1.5F);
            x1 = centre + cyui::dp(1.5F);
        }
        const auto colour = detail::marker_colour(marker.kind);
        list->AddRectFilled({x0, origin.y + cyui::dp(2)}, {x1, max.y - cyui::dp(2)}, cyui::alpha(colour, 0.85F), cyui::dp(2));
        if (hovered && mouse >= x0 - cyui::dp(2) && mouse <= x1 + cyui::dp(2)) under = i;
    }
    list->PopClipRect();
    if (under) {
        const auto& marker = markers[*under];
        const auto text = detail::tr(detail::marker_label(marker.kind)) + "\n" + marker.label + "\n"
            + detail::range_text(marker.frames, rate);
        ImGui::SetTooltip("%s", text.c_str());
        if (clicked) return under;
    }
    return {};
}

// Translucent bands of the ranged markers over a time view.
void marker_bands(std::span<const Marker> markers, cyui::Range view, int rate, ImVec2 min, ImVec2 max) {
    if (!view.valid() || rate <= 0) return;
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(min, max, true);
    const auto width = max.x - min.x;
    for (const auto& marker : markers) {
        const auto x0 = view_x(seconds(marker.frames.begin, rate), view, min.x, width);
        const auto x1 = view_x(seconds(marker.frames.end, rate), view, min.x, width);
        if (x1 < min.x || x0 > max.x) continue;
        const auto colour = detail::marker_colour(marker.kind);
        if (x1 - x0 < cyui::dp(2)) list->AddLine({x0, min.y}, {x0, max.y}, cyui::alpha(colour, 0.55F), cyui::dp(1));
        else list->AddRectFilled({x0, min.y}, {x1, max.y}, cyui::alpha(colour, 0.10F));
    }
    list->PopClipRect();
}

} // namespace

SignalDisplay prepare_signal_display(int sample_rate, FrameRange coverage, std::span<const WaveformPoint> waveform,
    const Spectrum* spectrum, const Spectrogram* spectrogram) {
    require(sample_rate > 0 && coverage.begin < coverage.end, "Invalid signal coverage");
    SignalDisplay result;
    result.sample_rate = sample_rate;
    result.coverage = coverage;

    if (!waveform.empty()) {
        require(waveform.front().frames.begin == coverage.begin && waveform.back().frames.end == coverage.end &&
            waveform.front().frames.end > coverage.begin, "Waveform does not match signal coverage");
        const auto width = waveform.front().frames.end - coverage.begin;
        auto next_frame = coverage.begin;
        result.waveform.reserve(waveform.size());
        for (std::size_t i = 0; i < waveform.size(); ++i) {
            const auto& point = waveform[i];
            const auto expected = std::min(width, coverage.end - next_frame);
            require(expected > 0 && point.frames.begin == next_frame && point.frames.end == next_frame + expected,
                "Waveform blocks must form a uniform grid");
            result.waveform.push_back({point.min, point.max});
            next_frame = point.frames.end;
        }
        const auto start = seconds(coverage.begin, sample_rate);
        const auto span = static_cast<double>(width) * waveform.size() / sample_rate;
        result.waveform_grid = {start, start + span};
    }

    if (spectrum && !spectrum->bins.empty()) {
        require(std::isfinite(spectrum->bin_width_hz) && spectrum->bin_width_hz > 0, "Invalid spectrum grid");
        result.spectrum_scale = spectrum->scale;
        result.spectrum_db.reserve(spectrum->bins.size());
        for (std::size_t i = 1; i < spectrum->bins.size(); ++i) {
            result.spectrum_db.push_back({i * spectrum->bin_width_hz, level_db(spectrum->bins[i], spectrum->scale)});
        }
        if (result.spectrum_db.size() > 8192) result.spectrum_db = cyui::reducePlot(result.spectrum_db, 8192);
    }

    if (spectrogram && !spectrogram->window_start_frames.empty()) {
        const auto& starts = spectrogram->window_start_frames;
        const auto bins = spectrogram->bins_per_frame;
        const auto hop = spectrogram->settings.hop_size;
        require(bins && hop && spectrogram->bin_width_hz > 0 && std::isfinite(spectrogram->bin_width_hz)
            && spectrogram->bins.size() % bins == 0 && spectrogram->bins.size() / bins == starts.size()
            && starts.front() >= coverage.begin && starts.back() < coverage.end, "Invalid spectrogram grid");
        for (std::size_t i = 1; i < starts.size(); ++i) {
            require(starts[i] > starts[i - 1] && starts[i] - starts[i - 1] == hop, "Spectrogram hop is not uniform");
        }
        result.spectrogram_scale = spectrogram->scale;
        result.spectrogram_starts = starts;
        result.spectrogram_bins = bins;
        result.spectrogram_bin_hz = spectrogram->bin_width_hz;
        result.spectrogram_hop = hop;
        result.spectrogram_db.reserve(spectrogram->bins.size());
        for (const auto value : spectrogram->bins) {
            result.spectrogram_db.push_back(static_cast<float>(level_db(value, spectrogram->scale)));
        }
    }
    return result;
}

SignalInteraction draw_signal(const char* id, SignalState& state, const SignalDisplay& display,
    std::optional<std::uint64_t> playhead, std::span<const Marker> markers, std::span<const TrackOverlay> tracks) {
    const cyui::ScopedID scope(id);
    SignalInteraction interaction;
    if (display.sample_rate <= 0 || display.coverage.begin >= display.coverage.end) return interaction;
    const auto rate = display.sample_rate;
    const cyui::Range time{seconds(display.coverage.begin, rate), seconds(display.coverage.end, rate)};
    const auto window_count = display.spectrogram_starts.size();
    const bool has_spectrogram = window_count && display.spectrogram_bins && state.show_spectrogram;
    const bool show_legend = has_spectrogram && ImGui::GetContentRegionAvail().x > cyui::dp(150);
    const bool changed = state.coverage.begin != display.coverage.begin || state.coverage.end != display.coverage.end
        || state.sample_rate != rate;
    if (!state.initialized || changed) {
        state.coverage = display.coverage;
        state.sample_rate = rate;
        state.waveform.view = time;
        state.spectrogram = {{time, false}, {{0, rate / 2.0}, false}};
        state.spectrum = {{{0, 0}, true}, {{display_floor, 6}, false}};
        state.initialized = true;
    }
    const auto legend = !show_legend ? 0.0F : state.legend_width >= 0 ? state.legend_width : cyui::dp(spectrogram_legend_width);
    const auto view_width = std::max(1.0F, ImGui::GetContentRegionAvail().x - legend);
    const std::span<const Marker> visible = state.show_markers ? markers : std::span<const Marker>{};

    if (!display.waveform.empty()) {
        if (!visible.empty()) {
            if (const auto clicked = marker_lane(visible, state.waveform.view, rate, view_width)) interaction.marker = clicked;
        }
        const cyui::WaveformData wave{display.waveform_grid, {display.waveform}};
        const auto cursor = playhead ? seconds(*playhead, rate) : time.min - state.waveform.view.span();
        const auto result = cyui::waveform("##waveform", state.waveform, wave, cursor, {view_width, cyui::dp(130)});
        marker_bands(visible, state.waveform.view, rate, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        if (result.seek) interaction.seek = std::min(frame_at(result.time, display, false), display.coverage.end - 1);
        if (result.selectionChanged) {
            if (state.waveform.selection.valid()) {
                interaction.selection = FrameRange{frame_at(state.waveform.selection.min, display, false),
                    frame_at(state.waveform.selection.max, display, true)};
            } else if (!state.waveform.selecting) {
                interaction.selection_cleared = true;
            }
        }
        time_ruler(state.waveform.view, view_width);
    }

    if (has_spectrogram) {
        const auto dt = static_cast<double>(display.spectrogram_hop) / rate;
        const auto t0 = seconds(display.spectrogram_starts.front(), rate) - dt / 2;
        const auto df = display.spectrogram_bin_hz;
        const double last_frequency_edge = (static_cast<double>(display.spectrogram_bins) - 0.5) * df;
        const cyui::SpectrogramData data{display.spectrogram_db, window_count, display.spectrogram_bins,
            {t0, t0 + window_count * dt}, {-df / 2, last_frequency_edge}};
        cyui::SpectrogramOptions options;
        options.intensity = {std::clamp<double>(state.spectrogram_floor_db, -160, -20), 0};
        options.unit = unit(display.spectrogram_scale);
        options.legend = show_legend;
        if (!display.waveform.empty()) state.spectrogram.x.range = state.waveform.view;
        if (state.log_frequency != state.spectrogram.y.logarithmic) {
            // A logarithmic axis needs a positive lower bound: start at 20 Hz or the first bin.
            state.spectrogram.y.logarithmic = state.log_frequency;
            state.spectrogram.y.range = state.log_frequency ? cyui::Range{std::max(20.0, df), rate / 2.0} : cyui::Range{0, rate / 2.0};
        }
        const auto spectrum_room = state.show_spectrum && !display.spectrum_db.empty() ? cyui::dp(180) : 0.0F;
        const auto height = std::max(cyui::dp(150), ImGui::GetContentRegionAvail().y - spectrum_room - cyui::dp(8));
        const auto right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        const auto result = cyui::spectrogram("##spectrogram", state.spectrogram, data, {0, height}, options);
        if (result.valid) state.legend_width = std::max(0.0F, right - result.bounds.max.x);
        if (result.viewChanged) state.waveform.view = state.spectrogram.x.range;
        const bool region_mode = state.region_tool || ImGui::GetIO().KeyShift || state.region_anchor.has_value();
        if (result.clicked && !region_mode) interaction.seek = display.spectrogram_starts[result.frame];
        if (result.valid) {
            marker_bands(visible, state.spectrogram.x.range, rate, result.bounds.min, result.bounds.max);
            if (playhead) {
                const auto fraction = state.spectrogram.x.fraction(seconds(*playhead, rate));
                if (fraction >= 0 && fraction <= 1) {
                    const auto& bounds = result.bounds;
                    const float x = bounds.min.x + static_cast<float>(fraction) * bounds.size().x;
                    ImGui::GetWindowDrawList()->AddLine({x, bounds.min.y}, {x, bounds.max.y}, cyui::palette().accent, cyui::dp(1));
                }
            }
            if (state.waveform.selection.valid()) {
                const auto& bounds = result.bounds;
                const auto x0 = std::max(bounds.min.x, bounds.min.x + static_cast<float>(state.spectrogram.x.fraction(state.waveform.selection.min)) * bounds.size().x);
                const auto x1 = std::min(bounds.max.x, bounds.min.x + static_cast<float>(state.spectrogram.x.fraction(state.waveform.selection.max)) * bounds.size().x);
                if (x1 > x0) {
                    auto* list = ImGui::GetWindowDrawList();
                    list->AddLine({x0, bounds.min.y}, {x0, bounds.max.y}, cyui::alpha(cyui::palette().text, 0.6F), cyui::dp(1));
                    list->AddLine({x1, bounds.min.y}, {x1, bounds.max.y}, cyui::alpha(cyui::palette().text, 0.6F), cyui::dp(1));
                }
            }
        }
        // Measurement: a right click sets a reference point, the tooltip then shows the differences from it.
        if (result.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && std::isfinite(result.intensity)) {
            state.reference = cyui::Point{result.mouse.x, std::max(0.0, result.mouse.y)};
            state.reference_level = result.intensity;
        }
        if (result.valid && state.reference) {
            const auto& bounds = result.bounds;
            const auto fx = state.spectrogram.x.fraction(state.reference->x);
            const auto fy = state.spectrogram.y.fraction(state.reference->y);
            auto* list = ImGui::GetWindowDrawList();
            list->PushClipRect(bounds.min, bounds.max, true);
            const auto colour = cyui::alpha(cyui::palette().text, 0.85F);
            if (fx >= 0 && fx <= 1) {
                const auto x = bounds.min.x + static_cast<float>(fx) * bounds.size().x;
                list->AddLine({x, bounds.min.y}, {x, bounds.max.y}, colour, cyui::dp(1));
            }
            if (fy >= 0 && fy <= 1) {
                const auto y = bounds.max.y - static_cast<float>(fy) * bounds.size().y;
                list->AddLine({bounds.min.x, y}, {bounds.max.x, y}, colour, cyui::dp(1));
            }
            list->PopClipRect();
        }
        if (result.valid) {
            const auto& bounds = result.bounds;
            const auto to_x = [&](double t) { return bounds.min.x + static_cast<float>(state.spectrogram.x.fraction(t)) * bounds.size().x; };
            const auto to_y = [&](double f) { return bounds.max.y - static_cast<float>(state.spectrogram.y.fraction(f)) * bounds.size().y; };
            auto* list = ImGui::GetWindowDrawList();
            list->PushClipRect(bounds.min, bounds.max, true);
            // Frequency tracks of a plugin result (pitch, formants, dominant frequency).
            for (std::size_t t = 0; t < tracks.size(); ++t) {
                const auto colour = cyui::categorical(static_cast<int>(t) + 2);
                const auto& points = tracks[t].points;
                for (std::size_t i = 1; i < points.size(); ++i) {
                    const auto& a = points[i - 1];
                    const auto& b = points[i];
                    if (!std::isfinite(a.y) || !std::isfinite(b.y) || b.x - a.x > 0.25) continue;
                    list->AddLine({to_x(a.x), to_y(a.y)}, {to_x(b.x), to_y(b.y)}, colour, cyui::dp(2));
                }
                for (const auto& point : points) {
                    if (!std::isfinite(point.y)) continue;
                    const auto x = to_x(point.x);
                    if (x >= bounds.min.x && x <= bounds.max.x) {
                        list->AddText({x + cyui::dp(3), to_y(point.y) - cyui::dp(14)}, colour, tracks[t].label.c_str());
                        break;
                    }
                }
            }
            // Regions drawn by the user.
            const auto accent = cyui::palette().accent;
            for (std::size_t i = 0; i < state.regions.size(); ++i) {
                const auto& region = state.regions[i];
                const ImVec2 a{to_x(seconds(region.frames.begin, rate)), to_y(region.band.high_hz)};
                const ImVec2 b{to_x(seconds(region.frames.end, rate)), to_y(std::max(region.band.low_hz, state.spectrogram.y.range.min))};
                list->AddRectFilled(a, b, cyui::alpha(accent, 0.14F));
                list->AddRect(a, b, accent, 0, 0, cyui::dp(1.5F));
                list->AddText({a.x + cyui::dp(3), a.y + cyui::dp(2)}, accent, std::to_string(i + 1).c_str());
            }
            // Drawing a new region: Shift+drag, or drag with the region tool.
            if (result.hovered && region_mode && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                state.region_anchor = cyui::Point{result.mouse.x, std::max(0.0, result.mouse.y)};
            }
            if (state.region_anchor) {
                const auto mouse = ImGui::GetMousePos();
                const auto fx = std::clamp((mouse.x - bounds.min.x) / std::max(1.0F, bounds.size().x), 0.0F, 1.0F);
                const auto fy = std::clamp((bounds.max.y - mouse.y) / std::max(1.0F, bounds.size().y), 0.0F, 1.0F);
                const cyui::Point last{state.spectrogram.x.value(fx), std::max(0.0, state.spectrogram.y.value(fy))};
                const auto& anchor = *state.region_anchor;
                const ImVec2 a{to_x(anchor.x), to_y(anchor.y)};
                const ImVec2 b{to_x(last.x), to_y(last.y)};
                list->AddRectFilled(a, b, cyui::alpha(accent, 0.10F));
                list->AddRect(a, b, accent, 0, 0, cyui::dp(1));
                if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    const auto start_time = std::min(anchor.x, last.x);
                    const auto end_time = std::max(anchor.x, last.x);
                    const auto f0 = std::clamp(std::min(anchor.y, last.y), 0.0, rate / 2.0);
                    const auto f1 = std::clamp(std::max(anchor.y, last.y), 0.0, rate / 2.0);
                    const FrameRange frames{frame_at(start_time, display, false), frame_at(end_time, display, true)};
                    if (frames.end > frames.begin + display.spectrogram_hop && f1 - f0 > display.spectrogram_bin_hz) {
                        interaction.region = TimeFrequencyRegion{frames, {f0, f1}};
                    }
                    state.region_anchor.reset();
                }
            }
            list->PopClipRect();
        }
        if (result.hovered && std::isfinite(result.intensity)) {
            auto text = format_time(result.mouse.x) + "   " + hz_label(std::max(0.0, result.mouse.y)) + "   "
                + detail::fixed(result.intensity, 1) + " " + unit(display.spectrogram_scale);
            if (state.reference) {
                const auto delta_t = result.mouse.x - state.reference->x;
                const auto dfreq = std::max(0.0, result.mouse.y) - state.reference->y;
                text += "\nΔt " + detail::fixed(delta_t * 1000, 1) + " ms" + (std::abs(delta_t) > 1e-6 ? "  (" + detail::fixed(1 / std::abs(delta_t), 2) + " Hz)" : "")
                    + "   Δf " + (dfreq >= 0 ? "+" : "") + detail::fixed(dfreq, 1) + " Hz   ΔL "
                    + (result.intensity >= state.reference_level ? "+" : "") + detail::fixed(result.intensity - state.reference_level, 1) + " dB";
            } else {
                text += "\n" + detail::tr("Right click: set a measurement reference");
            }
            if (!state.region_tool && !state.region_anchor) text += "\n" + detail::tr("Shift+drag: outline a region");
            cyui::tooltip(text.c_str());
        }
    }

    if (state.show_spectrum && !display.spectrum_db.empty()) {
        if (!state.spectrum.x.range.valid()) {
            const auto left = display.spectrum_db.front().x;
            state.spectrum.x.range = {left, std::max(2 * left, display.spectrum_db.back().x)};
        }
        cyui::PlotSeries series;
        series.id = 1;
        series.label = unit(display.spectrum_scale);
        series.points = display.spectrum_db;
        series.style = cyui::PlotStyle::area;
        series.baseline = display_floor;
        series.fillAlpha = .18f;
        cyui::PlotOptions options;
        options.formatX = hz_label;
        options.formatY = [scale = display.spectrum_scale](double value) {
            return std::to_string(static_cast<int>(std::clamp(value, -10000., 10000.))) + " " + unit(scale);
        };
        const auto height = std::max(cyui::dp(120), std::min(cyui::dp(175), ImGui::GetContentRegionAvail().y));
        cyui::spectrum("##spectrum", state.spectrum, {&series, 1}, {0, height}, options);
    }

    if (display.waveform.empty() && !has_spectrogram && display.spectrum_db.empty()) {
        cyui::emptyState(detail::tr("No signal preview").c_str(), detail::tr("Run Signal preview for the selected range.").c_str());
    }
    return interaction;
}

namespace detail {

std::optional<FrameRange> draw_navigator(const char* id, const SignalOverview& overview, std::optional<FrameRange> loaded,
    std::optional<FrameRange> selection, std::optional<std::uint64_t> playhead, std::span<const Marker> markers) {
    const cyui::ScopedID scope(id);
    const auto width = std::max(cyui::dp(40), ImGui::GetContentRegionAvail().x);
    const auto height = cyui::dp(44);
    const auto origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##navigator", {width, height});
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const ImVec2 max{origin.x + width, origin.y + height};
    auto* list = ImGui::GetWindowDrawList();
    const auto& p = cyui::palette();
    list->AddRectFilled(origin, max, p.bg0, cyui::dp(3));
    list->AddRect(origin, max, p.line, cyui::dp(3));
    if (!overview.frames || overview.sample_rate <= 0) return {};
    const auto total = static_cast<double>(overview.frames);
    const auto x_of = [&](std::uint64_t frame) { return origin.x + static_cast<float>(frame / total) * width; };
    const auto frame_of = [&](float x) {
        const auto fraction = std::clamp((x - origin.x) / width, 0.0F, 1.0F);
        return std::min<std::uint64_t>(overview.frames, static_cast<std::uint64_t>(fraction * total));
    };
    list->PushClipRect(origin, max, true);
    // Envelope: every pixel column merges the overview points it covers.
    const auto mid = (origin.y + max.y) / 2;
    const auto half = height * 0.42F;
    const auto points = overview.peaks.size();
    const auto columns = static_cast<int>(std::clamp(width, 1.0F, 8192.0F));
    if (points) {
        for (int column = 0; column < columns; ++column) {
            const auto first = static_cast<std::size_t>(static_cast<double>(column) / columns * points);
            const auto last = std::max(first + 1, static_cast<std::size_t>(static_cast<double>(column + 1) / columns * points));
            float low = 0;
            float high = 0;
            for (auto i = first; i < std::min(last, points); ++i) {
                low = std::min(low, overview.peaks[i].minimum);
                high = std::max(high, overview.peaks[i].maximum);
            }
            const auto x = origin.x + (column + 0.5F) * width / columns;
            list->AddLine({x, mid - std::clamp(high, -1.F, 1.F) * half}, {x, mid - std::clamp(low, -1.F, 1.F) * half + 1},
                cyui::alpha(p.info, 0.75F));
        }
    }
    for (const auto& marker : markers) {
        const auto x = x_of(marker.frames.begin);
        list->AddRectFilled({x - cyui::dp(1), origin.y}, {x + cyui::dp(1), origin.y + cyui::dp(5)}, marker_colour(marker.kind));
    }
    if (selection && selection->end > selection->begin) {
        list->AddRectFilled({x_of(selection->begin), max.y - cyui::dp(4)}, {std::max(x_of(selection->end), x_of(selection->begin) + 2), max.y},
            p.accentDim);
    }
    if (loaded) {
        const auto x0 = x_of(loaded->begin);
        const auto x1 = std::max(x0 + cyui::dp(2), x_of(loaded->end));
        list->AddRectFilled({x0, origin.y}, {x1, max.y}, cyui::alpha(p.accent, 0.12F));
        list->AddRect({x0, origin.y}, {x1, max.y}, p.accent, 0, 0, cyui::dp(1.5F));
    }
    if (playhead) {
        const auto x = x_of(*playhead);
        list->AddLine({x, origin.y}, {x, max.y}, p.accent, cyui::dp(1.5F));
    }
    // Drag to choose a range, click to centre the current view length there.
    auto* storage = ImGui::GetStateStorage();
    const auto anchor_key = ImGui::GetID("##anchor");
    const auto mouse = ImGui::GetIO().MousePos;
    std::optional<FrameRange> picked;
    if (ImGui::IsItemActivated()) storage->SetFloat(anchor_key, mouse.x);
    if (active) {
        const auto anchor = storage->GetFloat(anchor_key, mouse.x);
        if (std::abs(mouse.x - anchor) > cyui::dp(3)) {
            list->AddRectFilled({std::min(anchor, mouse.x), origin.y}, {std::max(anchor, mouse.x), max.y}, p.selection);
        }
    }
    if (ImGui::IsItemDeactivated()) {
        const auto anchor = storage->GetFloat(anchor_key, mouse.x);
        if (std::abs(mouse.x - anchor) > cyui::dp(3)) {
            picked = FrameRange{frame_of(std::min(anchor, mouse.x)), frame_of(std::max(anchor, mouse.x))};
        } else {
            const auto length = loaded && loaded->end > loaded->begin ? loaded->end - loaded->begin
                : static_cast<std::uint64_t>(overview.sample_rate) * 30;
            const auto centre = frame_of(mouse.x);
            const auto begin = centre > length / 2 ? std::min(centre - length / 2, overview.frames - std::min(length, overview.frames)) : 0;
            picked = FrameRange{begin, std::min(overview.frames, begin + length)};
        }
        if (picked->end <= picked->begin) picked.reset();
    }
    const auto end_text = format_time(total / overview.sample_rate);
    list->AddText({origin.x + cyui::dp(4), origin.y + cyui::dp(2)}, p.textFaint, "00:00");
    list->AddText({max.x - ImGui::CalcTextSize(end_text.c_str()).x - cyui::dp(4), origin.y + cyui::dp(2)}, p.textFaint, end_text.c_str());
    list->PopClipRect();
    if (hovered && !active) {
        const auto text = format_time(static_cast<double>(frame_of(mouse.x)) / overview.sample_rate) + "\n"
            + tr("Click to centre the detailed view here, or drag to choose a range.");
        cyui::tooltip(text.c_str());
    }
    return picked;
}

} // namespace detail
} // namespace cy::audio::ui
