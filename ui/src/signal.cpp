#include "panels.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <limits>

namespace cy::audio::ui {
namespace {

constexpr double display_floor = -160;
constexpr float spectrogram_legend_width = 76.0F;
constexpr std::size_t waveform_block_size = 64;
constexpr std::size_t max_detail_values = 1'048'576;
constexpr std::size_t max_detail_windows = 768;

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
    if (step >= 0.001) return format_time(time);
    const auto digits = static_cast<int>(std::clamp(std::ceil(-std::log10(step)), 4.0, 9.0));
    char text[32];
    std::snprintf(text, sizeof(text), "%.*f s", digits, time);
    return text;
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
    auto step = nice_step(view.span() * label_width / width);
    const auto precise_width = ImGui::CalcTextSize(tick_text(view.max, step).c_str()).x + cyui::dp(18);
    if (precise_width > label_width) step = nice_step(view.span() * precise_width / width);
    if (view.max + step == view.max) return;
    list->PushClipRect(origin, max, true);
    for (auto t = std::ceil(view.min / step) * step; t <= view.max; t += step) {
        const auto x = origin.x + static_cast<float>((t - view.min) / view.span()) * width;
        list->AddLine({x, origin.y}, {x, origin.y + cyui::dp(4)}, p.lineStrong);
        const auto text = tick_text(t, step);
        const auto label_x = x + cyui::dp(3);
        if (label_x + ImGui::CalcTextSize(text.c_str()).x <= max.x) {
            list->AddText({label_x, origin.y + cyui::dp(2)}, p.textDim, text.c_str());
        }
    }
    list->PopClipRect();
}

float view_x(double time, cyui::Range view, float left, float width) {
    return left + static_cast<float>((time - view.min) / view.span()) * width;
}

cyui::Peak sample_extrema(const SignalDisplay& display, std::size_t first, std::size_t last) {
    cyui::Peak peak{display.samples[first], display.samples[first]};
    while (first < last) {
        cyui::Peak next{display.samples[first], display.samples[first]};
        if (first % waveform_block_size == 0 && last - first >= waveform_block_size) {
            next = display.sample_blocks[first / waveform_block_size];
            first += waveform_block_size;
        } else {
            ++first;
        }
        peak.minimum = std::min(peak.minimum, next.minimum);
        peak.maximum = std::max(peak.maximum, next.maximum);
    }
    return peak;
}

void draw_samples(const SignalDisplay& display, cyui::Range view, ImVec2 min, ImVec2 max,
    std::optional<std::uint64_t> playhead) {
    const auto width = max.x - min.x;
    if (!view.valid() || width < 1) return;
    const auto to_x = [&](std::uint64_t frame) { return view_x(seconds(frame, display.sample_rate), view, min.x, width); };
    const auto mid = (min.y + max.y) / 2;
    const auto to_y = [&](float sample) { return mid - std::clamp(sample, -1.F, 1.F) * (max.y - min.y) * 0.45F; };
    const auto& palette = cyui::palette();
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(min, max, true);
    list->AddLine({min.x, mid}, {max.x, mid}, palette.grid, cyui::dp(1));
    const auto columns = static_cast<int>(std::clamp(width, 1.F, 8192.F));
    const auto begin = display.coverage.begin;
    if (view.span() * display.sample_rate <= columns) {
        const auto first = frame_at(view.min, display, false) - begin;
        const auto last = std::min<std::uint64_t>(frame_at(view.max, display, true) - begin + 1, display.samples.size());
        std::vector<ImVec2> points;
        points.reserve(static_cast<std::size_t>(last - first));
        for (auto i = first; i < last; ++i) points.push_back({to_x(begin + i), to_y(display.samples[i])});
        if (points.size() > 1) list->AddPolyline(points.data(), static_cast<int>(points.size()), palette.info, 0, cyui::dp(1));
        if (view.span() * display.sample_rate < width / cyui::dp(8)) {
            for (const auto point : points) list->AddCircleFilled(point, cyui::dp(2), palette.info, 8);
        }
    } else {
        auto first = frame_at(view.min, display, true) - begin;
        for (int i = 0; i < columns; ++i) {
            const auto last = frame_at(view.min + (i + 1.0) / columns * view.span(), display, true) - begin;
            if (last == first) continue;
            const auto peak = sample_extrema(display, static_cast<std::size_t>(first), static_cast<std::size_t>(last));
            const auto x = min.x + (i + 0.5F) / columns * width;
            const auto top = to_y(peak.maximum);
            list->AddLine({x, top}, {x, std::max(top + cyui::dp(1), to_y(peak.minimum))}, palette.info, cyui::dp(1));
            first = last;
        }
    }
    if (playhead && view.contains(seconds(*playhead, display.sample_rate))) {
        const auto x = to_x(*playhead);
        list->AddLine({x, min.y}, {x, max.y}, palette.accent, cyui::dp(2));
    }
    list->PopClipRect();
}

std::size_t detail_window_budget(const SignalDisplay& display) {
    return std::min(max_detail_windows, max_detail_values / display.spectrogram_bins);
}

std::optional<SpectrogramRequest> plan_detail(const SignalDisplay& display, cyui::Range view, float width) {
    if (display.samples.empty() || display.spectrogram_hop <= 1 || !display.spectrogram_bins || !view.valid()) return {};
    const auto budget = detail_window_budget(display);
    if (budget < 2) return {};
    const FrameRange visible{frame_at(view.min, display, false), frame_at(view.max, display, true)};
    if (visible.end <= visible.begin) return {};
    const auto margin = (visible.end - visible.begin) / 2;
    const FrameRange frames{visible.begin - std::min(margin, visible.begin - display.coverage.begin),
        visible.end + std::min(margin, display.coverage.end - visible.end)};
    const auto columns = std::clamp(width / cyui::dp(3), 32.F, 384.F);
    const auto ideal = std::max<std::size_t>(1, static_cast<std::size_t>((visible.end - visible.begin) / columns));
    const auto budget_hop = 1 + (frames.end - frames.begin - 1) / budget;
    const auto hop = std::max(static_cast<std::size_t>(budget_hop), std::bit_floor(ideal));
    if (hop > display.spectrogram_hop / 2) return {};
    return SpectrogramRequest{frames, hop};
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
        result.spectrogram_settings = spectrogram->settings;
        result.spectrogram_db.reserve(spectrogram->bins.size());
        for (const auto value : spectrogram->bins) {
            result.spectrogram_db.push_back(static_cast<float>(level_db(value, spectrogram->scale)));
        }
    }
    return result;
}

void set_waveform_samples(SignalDisplay& display, std::vector<float> mono) {
    require(mono.size() == display.coverage.end - display.coverage.begin && !mono.empty(),
        "PCM samples must match the display coverage");
    std::vector<cyui::Peak> blocks;
    blocks.reserve(1 + (mono.size() - 1) / waveform_block_size);
    for (std::size_t first = 0; first < mono.size(); first += waveform_block_size) {
        const auto last = first + std::min(waveform_block_size, mono.size() - first);
        const auto [low, high] = std::minmax_element(mono.begin() + first, mono.begin() + last);
        blocks.push_back({*low, *high});
    }
    display.samples = std::move(mono);
    display.sample_blocks = std::move(blocks);
}

SignalDisplay refine_spectrogram(const SignalDisplay& display, const SpectrogramRequest& request) {
    const auto& frames = request.frames;
    require(frames.begin >= display.coverage.begin && frames.end <= display.coverage.end && frames.end > frames.begin
        && !display.samples.empty() && display.spectrogram_bins && request.hop_size && request.hop_size < display.spectrogram_hop,
        "Invalid spectrogram detail request");
    auto settings = display.spectrogram_settings;
    settings.hop_size = request.hop_size;
    const auto windows = 1 + (frames.end - frames.begin - 1) / settings.hop_size;
    require(windows <= detail_window_budget(display), "Spectrogram detail exceeds the display budget");
    const auto length = static_cast<std::size_t>((windows - 1) * settings.hop_size) + settings.window_size;
    auto samples = std::span<const float>(display.samples).subspan(static_cast<std::size_t>(frames.begin - display.coverage.begin));
    std::vector<float> padded;
    if (samples.size() < length) {
        // At the end of the loaded PCM, the FFT still needs a complete window.
        padded.assign(samples.begin(), samples.end());
        padded.resize(length);
        samples = padded;
    } else {
        samples = samples.first(length);
    }
    auto matrix = spectrogram({samples, display.sample_rate, 1}, settings);
    for (auto& start : matrix.window_start_frames) start += frames.begin;
    return prepare_signal_display(display.sample_rate, frames, {}, nullptr, &matrix);
}

SignalInteraction draw_signal(const char* id, SignalState& state, const SignalDisplay& display,
    std::optional<std::uint64_t> playhead, std::span<const Marker> markers, std::span<const TrackOverlay> tracks,
    const SignalDisplay* spectrogram_detail, bool request_spectrogram_detail) {
    const cyui::ScopedID scope(id);
    SignalInteraction interaction;
    if (display.sample_rate <= 0 || display.coverage.begin >= display.coverage.end) return interaction;
    const auto rate = display.sample_rate;
    const cyui::Range time{seconds(display.coverage.begin, rate), seconds(display.coverage.end, rate)};
    const bool has_waveform = !display.samples.empty() || !display.waveform.empty();
    const bool has_spectrogram = !display.spectrogram_starts.empty() && display.spectrogram_bins && state.show_spectrogram;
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
    if (state.detail_source != &display) {
        state.detail_source = &display;
        state.last_detail_request.reset();
        state.detail_after = 0;
    }
    const auto legend = !show_legend ? 0.0F : state.legend_width >= 0 ? state.legend_width : cyui::dp(spectrogram_legend_width);
    const auto view_width = std::max(1.0F, ImGui::GetContentRegionAvail().x - legend);
    const std::span<const Marker> visible = state.show_markers ? markers : std::span<const Marker>{};

    if (has_waveform) {
        if (!visible.empty()) {
            if (const auto clicked = marker_lane(visible, state.waveform.view, rate, view_width)) interaction.marker = clicked;
        }
        const auto wave = display.samples.empty() ? cyui::WaveformData{display.waveform_grid, {display.waveform}}
                                                  : cyui::WaveformData{time, {}};
        const auto cursor = playhead ? seconds(*playhead, rate) : time.min - state.waveform.view.span();
        const auto result = cyui::waveform("##waveform", state.waveform, wave, cursor, {view_width, cyui::dp(130)});
        if (!display.samples.empty()) {
            draw_samples(display, state.waveform.view, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), playhead);
        }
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
        if (has_waveform) state.spectrogram.x.range = state.waveform.view;
        const auto view = state.spectrogram.x.range;
        const auto visible_begin = frame_at(view.min, display, false);
        const auto visible_end = frame_at(view.max, display, true);
        const auto planned = plan_detail(display, view, view_width);
        const bool use_detail = planned && spectrogram_detail && !spectrogram_detail->spectrogram_starts.empty()
            && visible_begin >= spectrogram_detail->coverage.begin && visible_end <= spectrogram_detail->coverage.end;
        const auto& spectral = use_detail ? *spectrogram_detail : display;
        const auto window_count = spectral.spectrogram_starts.size();
        const auto dt = static_cast<double>(spectral.spectrogram_hop) / rate;
        const auto t0 = seconds(spectral.spectrogram_starts.front(), rate) - dt / 2;
        const auto df = spectral.spectrogram_bin_hz;
        const double last_frequency_edge = (static_cast<double>(spectral.spectrogram_bins) - 0.5) * df;
        const cyui::SpectrogramData data{spectral.spectrogram_db, window_count, spectral.spectrogram_bins,
            {t0, t0 + window_count * dt}, {-df / 2, last_frequency_edge}};
        cyui::SpectrogramOptions options;
        options.intensity = {std::clamp<double>(state.spectrogram_floor_db, -160, -20), 0};
        options.unit = unit(spectral.spectrogram_scale);
        options.legend = show_legend;
        options.axes = false;
        options.maxCells = 262144;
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
        if (!has_waveform) time_ruler(state.spectrogram.x.range, result.bounds.size().x);
        const auto now = ImGui::GetTime();
        if (ImGui::GetIO().MouseWheel != 0
            || state.waveform.panning || state.waveform.selecting || state.spectrogram.dragging || state.region_anchor) {
            state.detail_after = now + 0.12;
        }
        if (request_spectrogram_detail && planned && now >= state.detail_after
            && (!use_detail || spectrogram_detail->spectrogram_hop > planned->hop_size)) {
            const auto& last = state.last_detail_request;
            if (!last || last->frames.begin != planned->frames.begin || last->frames.end != planned->frames.end
                || last->hop_size != planned->hop_size) {
                interaction.spectrogram_request = planned;
                state.last_detail_request = planned;
            }
        }
        const bool region_mode = state.region_tool || ImGui::GetIO().KeyShift || state.region_anchor.has_value();
        if (result.clicked && !region_mode) interaction.seek = spectral.spectrogram_starts[result.frame];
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
            for (int i = 1; i <= 4; ++i) {
                const auto frequency = state.spectrogram.y.value(i / 4.0);
                const auto label = hz_label(frequency);
                const auto y = std::max(bounds.min.y + cyui::dp(3), to_y(frequency) - ImGui::GetFontSize() / 2);
                const ImVec2 p{bounds.min.x + cyui::dp(4), y};
                const auto size = ImGui::CalcTextSize(label.c_str());
                list->AddRectFilled({p.x - cyui::dp(2), p.y}, {p.x + size.x + cyui::dp(2), p.y + size.y}, cyui::alpha(cyui::palette().bg0, 0.8F));
                list->AddText(p, cyui::palette().text, label.c_str());
            }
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
                    if (frames.end > frames.begin + spectral.spectrogram_hop && f1 - f0 > df) {
                        interaction.region = TimeFrequencyRegion{frames, {f0, f1}};
                    }
                    state.region_anchor.reset();
                }
            }
            list->PopClipRect();
        }
        if (result.hovered && std::isfinite(result.intensity)) {
            auto text = tick_text(result.mouse.x, std::min(dt, 0.01)) + "   " + hz_label(std::max(0.0, result.mouse.y)) + "   "
                + detail::fixed(result.intensity, 1) + " " + unit(spectral.spectrogram_scale);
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
            ImGui::SetTooltip("%s", text.c_str());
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

    if (!has_waveform && !has_spectrogram && display.spectrum_db.empty()) {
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
