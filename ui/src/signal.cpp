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

std::string hz(double value) {
    char text[32];
    if (value >= 1000) std::snprintf(text, sizeof(text), "%.3g kHz", value / 1000);
    else std::snprintf(text, sizeof(text), "%.3g Hz", value);
    return text;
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
    std::optional<std::uint64_t> playhead) {
    const cyui::ScopedID scope(id);
    SignalInteraction interaction;
    if (display.sample_rate <= 0 || display.coverage.begin >= display.coverage.end) return interaction;
    const auto rate = display.sample_rate;
    const cyui::Range time{seconds(display.coverage.begin, rate), seconds(display.coverage.end, rate)};
    const auto window_count = display.spectrogram_starts.size();
    const bool has_spectrogram = window_count && display.spectrogram_bins;
    const bool show_legend = has_spectrogram && ImGui::GetContentRegionAvail().x > cyui::dp(150);
    if (!state.initialized) {
        state.waveform.view = time;
        state.spectrogram = {{time, false}, {{0, rate / 2.0}, false}};
        state.spectrum = {{{0, 0}, true}, {{display_floor, 6}, false}};
        state.initialized = true;
    }

    if (!display.waveform.empty()) {
        cyui::sectionTitle(detail::tr("Waveform").c_str());
        const cyui::WaveformData wave{display.waveform_grid, {display.waveform}};
        const auto cursor = playhead ? seconds(*playhead, rate) : time.min - state.waveform.view.span();
        const auto result = cyui::waveform("##waveform", state.waveform, wave, cursor,
            cyui::dp(show_legend ? -spectrogram_legend_width : 0.0F, 115));
        if (result.seek) interaction.seek = std::min(frame_at(result.time, display, false), display.coverage.end - 1);
        if (result.selectionChanged && state.waveform.selection.valid()) {
            interaction.selection = FrameRange{frame_at(state.waveform.selection.min, display, false),
                frame_at(state.waveform.selection.max, display, true)};
        }
        cyui::textDim("%.3f s   —   %.3f s", state.waveform.view.min, state.waveform.view.max);
    }

    if (has_spectrogram) {
        cyui::sectionTitle(detail::tr("Spectrogram").c_str());
        const auto dt = static_cast<double>(display.spectrogram_hop) / rate;
        const auto t0 = seconds(display.spectrogram_starts.front(), rate) - dt / 2;
        const auto df = display.spectrogram_bin_hz;
        const double last_frequency_edge = (static_cast<double>(display.spectrogram_bins) - 0.5) * df;
        const cyui::SpectrogramData data{display.spectrogram_db, window_count, display.spectrogram_bins,
            {t0, t0 + window_count * dt}, {-df / 2, last_frequency_edge}};
        cyui::SpectrogramOptions options;
        options.intensity = {-100, 0};
        options.unit = unit(display.spectrogram_scale);
        options.legend = show_legend;
        if (!display.waveform.empty()) state.spectrogram.x.range = state.waveform.view;
        const auto result = cyui::spectrogram("##spectrogram", state.spectrogram, data, cyui::dp(0, 250), options);
        if (result.viewChanged) state.waveform.view = state.spectrogram.x.range;
        if (result.clicked) interaction.seek = display.spectrogram_starts[result.frame];
        if (result.valid && playhead) {
            const auto fraction = state.spectrogram.x.fraction(seconds(*playhead, rate));
            if (fraction >= 0 && fraction <= 1) {
                const auto& bounds = result.bounds;
                const float x = bounds.min.x + static_cast<float>(fraction) * bounds.size().x;
                ImGui::GetWindowDrawList()->AddLine({x, bounds.min.y}, {x, bounds.max.y}, cyui::palette().accent, cyui::dp(1));
            }
        }
    }

    if (!display.spectrum_db.empty()) {
        cyui::sectionTitle(detail::tr("Spectrum").c_str());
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
        options.formatX = hz;
        options.formatY = [scale = display.spectrum_scale](double value) {
            return std::to_string(static_cast<int>(std::clamp(value, -10000., 10000.))) + " " + unit(scale);
        };
        cyui::spectrum("##spectrum", state.spectrum, {&series, 1}, cyui::dp(0, 190), options);
    }

    if (display.waveform.empty() && !has_spectrogram && display.spectrum_db.empty()) {
        cyui::emptyState(detail::tr("No signal preview").c_str(), detail::tr("Run Signal preview for the selected range.").c_str());
    }
    return interaction;
}

} // namespace cy::audio::ui
