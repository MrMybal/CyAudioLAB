#include "panels.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <type_traits>

namespace cy::audio::ui {
namespace detail {

std::string label(const char* message, const char* id) {
    return tr(message) + "###" + id;
}

void display(std::string_view text) {
    if (text.empty()) text = absent;
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
}

void field(const char* label, std::string_view value) {
    cyui::property(tr(label).c_str());
    ImGui::PushTextWrapPos(0);
    display(value);
    ImGui::PopTextWrapPos();
}

void field_mono(const char* label, std::string_view value) {
    cyui::property(tr(label).c_str());
    const std::string text = value.empty() ? std::string(absent) : std::string(value);
    {
        const cyui::ScopedFont mono(cyui::monoFont());
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopTextWrapPos();
    }
    if (!value.empty() && ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        cyui::tooltip(tr("Click to copy").c_str());
        if (ImGui::IsItemClicked()) {
            ImGui::SetClipboardText(text.c_str());
            cyui::notify(tr("Copied to the clipboard").c_str(), cyui::Tone::success, 2);
        }
    }
}

void frame_field(const char* label, FrameRange frames) {
    field(label, std::to_string(frames.begin) + " – " + std::to_string(frames.end));
}

void time_field(const char* label, FrameRange frames, int sample_rate) {
    if (sample_rate <= 0) {
        frame_field(label, frames);
        return;
    }
    auto text = range_text(frames, sample_rate);
    if (frames.end > frames.begin) text += "  (" + fixed(static_cast<double>(frames.end - frames.begin) / sample_rate, 3) + " s)";
    field(label, text);
    cyui::tooltip((tr("Frames") + " " + std::to_string(frames.begin) + " – " + std::to_string(frames.end)).c_str());
}

namespace {
int resize_string(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto& text = *static_cast<std::string*>(data->UserData);
        text.resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = text.data();
    }
    return 0;
}
} // namespace

bool input_text(const char* id, std::string& text, const char* hint, bool multiline, float height) {
    constexpr auto flags = ImGuiInputTextFlags_CallbackResize;
    if (multiline) {
        return ImGui::InputTextMultiline(id, text.data(), text.capacity() + 1, {-1, height}, flags, resize_string, &text);
    }
    if (hint) return ImGui::InputTextWithHint(id, hint, text.data(), text.capacity() + 1, flags, resize_string, &text);
    return ImGui::InputText(id, text.data(), text.capacity() + 1, flags, resize_string, &text);
}

void status_badge(const char* english, cyui::Tone tone) {
    cyui::badge(tr(english).c_str(), tone);
}

} // namespace detail

namespace {

using detail::absent;
using detail::display;
using detail::field;
using detail::field_mono;
using detail::fixed;
using detail::frame_field;
using detail::label;
using detail::number;
using detail::path_text;
using detail::time_field;
using detail::tr;
using detail::ResultKind;
using detail::ResultRef;

void labels(const char* const* columns, int count) {
    for (int i = 0; i < count; ++i) ImGui::TableSetupColumn(label(columns[i]).c_str());
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
}

void cell(std::string_view value) {
    ImGui::TableNextColumn();
    const auto line = value.substr(0, value.find_first_of("\r\n"));
    display(line);
    if ((value.size() > 20 || line != value) && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%.*s", static_cast<int>(std::min<std::size_t>(value.size(), 8192)), value.data());
    }
}

void cell_tone(std::string_view value, cyui::Tone tone) {
    ImGui::TableNextColumn();
    const std::string text(value);
    if (tone == cyui::Tone::neutral) ImGui::TextUnformatted(text.c_str());
    else cyui::textColoured(cyui::toneColour(tone), "%s", text.c_str());
}

// A table limited in height, with a "go to" button on each row when the context allows it.
template<class Row, std::size_t Columns>
void table(const char* id, const std::array<const char*, Columns>& columns, const std::vector<Row>& rows, auto render,
    float max_height = 260) {
    if (rows.empty()) return;
    constexpr auto flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame
        | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
    const auto row_height = ImGui::GetFrameHeightWithSpacing();
    const auto height = std::min(cyui::dp(max_height), row_height * (static_cast<float>(rows.size()) + 1.5F));
    if (!ImGui::BeginTable(id, static_cast<int>(Columns), flags, {0, height})) return;
    labels(columns.data(), static_cast<int>(Columns));
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(std::min<std::size_t>(rows.size(), std::numeric_limits<int>::max())));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const cyui::ScopedID row_id(i);
            ImGui::TableNextRow();
            render(rows[static_cast<std::size_t>(i)], i);
        }
    }
    ImGui::EndTable();
}

void tags(const char* id, const char* title, const Tags& values) {
    if (values.empty()) return;
    const cyui::ScopedID scope(id);
    if (!ImGui::TreeNodeEx(label(title).c_str(), ImGuiTreeNodeFlags_SpanAvailWidth)) return;
    if (cyui::beginProperties("##tags")) {
        for (const auto& [key, value] : values) {
            cyui::property(key.c_str());
            ImGui::PushTextWrapPos(0);
            display(value);
            ImGui::PopTextWrapPos();
        }
        cyui::endProperties();
    }
    ImGui::TreePop();
}

const char* finding_label(FindingKind kind) {
    switch (kind) {
    case FindingKind::silence: return "Silence";
    case FindingKind::full_scale: return "Full scale";
    case FindingKind::level_jump: return "Level jump";
    case FindingKind::spectral_change: return "Spectral change";
    case FindingKind::persistent_tone: return "Persistent tone";
    }
    return "Unavailable";
}

const char* change_label(SignalChangeKind kind) {
    switch (kind) {
    case SignalChangeKind::level: return "Level";
    case SignalChangeKind::high_frequency_balance: return "High-frequency balance";
    case SignalChangeKind::channel_correlation: return "Channel correlation";
    case SignalChangeKind::sample_jump: return "Sample jump";
    }
    return "Unavailable";
}

const char* file_status(CaseFileStatus status) {
    switch (status) {
    case CaseFileStatus::verified: return "Verified";
    case CaseFileStatus::missing: return "Missing";
    case CaseFileStatus::mismatch: return "Mismatch";
    case CaseFileStatus::unreadable: return "Unreadable";
    }
    return "Unavailable";
}

cyui::Tone file_tone(CaseFileStatus status) {
    return status == CaseFileStatus::verified ? cyui::Tone::success : cyui::Tone::error;
}

const char* file_kind(CaseFileKind kind) {
    switch (kind) {
    case CaseFileKind::source: return "Source";
    case CaseFileKind::excerpt: return "Excerpt";
    case CaseFileKind::filtered_excerpt: return "Filtered excerpt";
    case CaseFileKind::c2pa_sidecar: return "C2PA sidecar";
    }
    return "Unavailable";
}

// ---------------------------------------------------------------- Result details

struct Detail {
    const CaseDocument& document;
    const ResultRef& ref;
    detail::DetailContext context;
    int rate{};

    [[nodiscard]] bool interactive() const {
        return context.state && context.data && context.requests && context.data->source
            && context.data->source->sha256 == ref.source;
    }
    // A small button that focuses the signal page on a range of the analysed source.
    void go_to(FrameRange frames) const {
        if (!interactive()) return;
        const cyui::ScopedID id("go");
        if (cyui::iconButton(cyui::icon::forward, tr("Show in signal").c_str(), false, 0, {ImGui::GetFrameHeight(), ImGui::GetFrameHeight() * 0.8F})) {
            detail::focus_range(*context.state, *context.data, frames, *context.requests);
        }
    }
    [[nodiscard]] std::string time(std::uint64_t frame) const {
        return rate > 0 ? format_frames_as_time(frame, rate) : std::to_string(frame);
    }
    [[nodiscard]] std::string range(const std::optional<FrameRange>& frames) const {
        return frames ? detail::range_text(*frames, rate) : std::string(absent);
    }
};

cyui::PlotState& plot_state(const Detail& d, cyui::PlotState initial) {
    static thread_local cyui::PlotState scratch;
    if (!d.context.state) {
        scratch = initial;
        return scratch;
    }
    auto& state = *d.context.state;
    if (state.result_view != d.ref.id) {
        state.result_view = d.ref.id;
        state.result_plot = initial;
        state.result_spectrogram = {};
        state.result_waveform = {};
    }
    return state.result_plot;
}

std::string hz_format(double value) {
    return detail::hz(value);
}

void spectrum_plot(const Detail& d, const Spectrum& spectrum) {
    std::vector<cyui::Point> points;
    points.reserve(spectrum.bins.size());
    for (std::size_t i = 1; i < spectrum.bins.size(); ++i) {
        points.push_back({i * spectrum.bin_width_hz, spectral_db(spectrum.bins[i], spectrum.scale, -160)});
    }
    if (points.size() > 8192) points = cyui::reducePlot(points, 8192);
    if (points.empty()) return;
    auto& state = plot_state(d, {{{points.front().x, std::max(points.front().x * 2, points.back().x)}, true}, {{-160, 6}, false}});
    cyui::PlotSeries series;
    series.id = 1;
    series.label = spectrum.scale == SpectralScale::amplitude ? "dBFS" : "dBFS/Hz";
    series.points = points;
    series.style = cyui::PlotStyle::area;
    series.baseline = -160;
    series.fillAlpha = .18f;
    cyui::PlotOptions options;
    options.formatX = hz_format;
    cyui::spectrum("##result-spectrum", state, {&series, 1}, {0, cyui::dp(220)}, options);
}

void spectrogram_view(const Detail& d, const Spectrogram& matrix) {
    if (matrix.window_start_frames.empty() || !matrix.bins_per_frame || d.rate <= 0
        || matrix.bins.size() != matrix.window_start_frames.size() * matrix.bins_per_frame) return;
    std::vector<float> values;
    values.reserve(matrix.bins.size());
    for (const auto value : matrix.bins) values.push_back(static_cast<float>(spectral_db(value, matrix.scale, -160)));
    const auto hop = static_cast<double>(matrix.settings.hop_size) / d.rate;
    const auto t0 = static_cast<double>(matrix.window_start_frames.front()) / d.rate - hop / 2;
    const auto df = matrix.bin_width_hz;
    const cyui::SpectrogramData data{values, matrix.window_start_frames.size(), matrix.bins_per_frame,
        {t0, t0 + matrix.window_start_frames.size() * hop}, {-df / 2, (matrix.bins_per_frame - 0.5) * df}};
    auto& state = plot_state(d, {{data.time, false}, {data.frequency, false}});
    cyui::SpectrogramOptions options;
    options.legend = true;
    options.unit = matrix.scale == SpectralScale::amplitude ? "dBFS" : "dBFS/Hz";
    cyui::spectrogram("##result-spectrogram", state, data, {0, cyui::dp(260)}, options);
}

void waveform_view(const Detail& d, const std::vector<WaveformPoint>& points) {
    if (points.empty() || d.rate <= 0) return;
    std::vector<cyui::Peak> peaks;
    peaks.reserve(points.size());
    for (const auto& point : points) peaks.push_back({point.min, point.max});
    const cyui::Range coverage{static_cast<double>(points.front().frames.begin) / d.rate,
        static_cast<double>(points.back().frames.end) / d.rate};
    static thread_local cyui::WaveformState scratch;
    auto& state = d.context.state ? d.context.state->result_waveform : scratch;
    if (!state.view.valid() || state.view.max <= coverage.min || state.view.min >= coverage.max) state.view = coverage;
    const cyui::WaveformData data{coverage, {cyui::ArrayView<cyui::Peak>(peaks)}};
    static_cast<void>(cyui::waveform("##result-waveform", state, data, coverage.min - 1, {0, cyui::dp(120)}));
}

void stats_fields(const SignalStats& stats) {
    field("Frames", std::to_string(stats.frames));
    field("Peak", detail::dbfs(stats.peak) + "  (" + number(stats.peak) + ")");
    field("RMS", detail::dbfs(stats.rms) + "  (" + number(stats.rms) + ")");
    field("DC offset", number(stats.dc_offset));
    field("Full-scale samples", std::to_string(stats.full_scale_samples));
}

void analysis_detail(const Detail& d, const RecordedAnalysis& record) {
    std::visit([&](const auto& result) {
        using T = std::decay_t<decltype(result)>;
        if constexpr (std::is_same_v<T, SignalStats>) {
            if (cyui::beginProperties("##stats")) {
                stats_fields(result);
                cyui::endProperties();
            }
        } else if constexpr (std::is_same_v<T, Spectrum>) {
            spectrum_plot(d, result);
        } else if constexpr (std::is_same_v<T, Spectrogram>) {
            spectrogram_view(d, result);
        } else if constexpr (std::is_same_v<T, std::vector<WaveformPoint>>) {
            waveform_view(d, result);
        } else if constexpr (std::is_same_v<T, SpectralPeaksReport>) {
            if (cyui::beginProperties("##peaks-band")) {
                field("Band", detail::hz(result.band.low_hz) + " – " + detail::hz(result.band.high_hz));
                field("Frequency resolution", detail::hz(result.bin_width_hz));
                cyui::endProperties();
            }
            const auto* report = &result;
            table("##peaks", std::array{"Rank", "Frequency", "Level"}, result.peaks, [report](const auto& peak, int i) {
                cell(std::to_string(i + 1));
                cell(detail::hz(peak.frequency_hz));
                cell(fixed(spectral_db(peak.value, report->scale), 1) + (report->scale == SpectralScale::amplitude ? " dBFS" : " dBFS/Hz"));
            });
            if (result.peaks.empty()) cyui::textDim("%s", tr("No peak found").c_str());
        } else {
            if (result.empty()) {
                cyui::callout(cyui::Tone::success, tr("No anomaly was found in the analysed range.").c_str());
                return;
            }
            table("##findings", std::array{"Type", "Time", "Measurement", ""}, result, [&d](const Finding& finding, int) {
                cell_tone(tr(finding_label(finding.kind)), cyui::Tone::warning);
                cell(d.range(finding.frames));
                cell(fixed(finding.measurement, 2) + " " + std::string(finding.unit()));
                ImGui::TableNextColumn();
                d.go_to(finding.frames);
            }, 320);
        }
    }, record.measurements);
}

void channel_stats_detail(const Detail&, const RecordedChannelStats& record) {
    if (cyui::beginProperties("##stats")) {
        field("Clipping threshold", number(record.settings.full_scale_threshold));
        cyui::endProperties();
    }
    table("##channels", std::array{"Channel", "Peak", "RMS", "DC offset", "Full-scale samples"}, record.channels, [](const auto& row, int i) {
        cell(std::to_string(i + 1));
        cell(detail::dbfs(row.peak));
        cell(detail::dbfs(row.rms));
        cell(number(row.dc_offset));
        cell_tone(std::to_string(row.full_scale_samples), row.full_scale_samples ? cyui::Tone::warning : cyui::Tone::neutral);
    });
}

void discontinuity_detail(const Detail& d, const RecordedDiscontinuityInspection& record) {
    if (cyui::beginProperties("##discontinuity-summary")) {
        field("Decoded blocks", std::to_string(record.report.decoded_blocks));
        field("Timestamped blocks", std::to_string(record.report.timestamped_blocks));
        field("Timestamp tolerance (s)", number(record.options.timestamp_tolerance_seconds));
        cyui::endProperties();
    }
    if (record.report.events.empty()) {
        cyui::callout(cyui::Tone::success, tr("No discontinuity was found.").c_str());
        return;
    }
    table("##discontinuities", std::array{"Time", "Timestamp gap", "Signal changes", ""}, record.report.events,
        [&d](const Discontinuity& row, int) {
            cell(d.time(row.frame));
            if (row.timestamp) cell_tone(fixed(row.timestamp->delta_seconds * 1000, 2) + " ms", cyui::Tone::warning);
            else cell(absent);
            if (row.signal) {
                std::string kinds;
                for (const auto& change : row.signal->changes) {
                    if (!kinds.empty()) kinds += ", ";
                    kinds += tr(change_label(change.kind));
                }
                cell(kinds);
            } else {
                cell(absent);
            }
            ImGui::TableNextColumn();
            d.go_to(row.signal ? row.signal->context : FrameRange{row.frame, row.frame});
        }, 320);
}

// Two timelines, one per recording, with the aligned passages joined and the changes highlighted.
void comparison_map(const RecordedComparison& record) {
    const auto& report = record.report;
    const auto reference_rate = report.reference_sample_rate > 0 ? report.reference_sample_rate : 1;
    const auto compared_rate = report.compared_sample_rate > 0 ? report.compared_sample_rate : 1;
    const auto reference_length = static_cast<double>(record.reference.frames_decoded) / reference_rate;
    const auto compared_length = static_cast<double>(record.compared.frames_decoded) / compared_rate;
    const auto longest = std::max({reference_length, compared_length, 1e-3});
    const auto width = std::max(cyui::dp(80), ImGui::GetContentRegionAvail().x);
    const auto lane = cyui::dp(18);
    const auto gap = cyui::dp(46);
    const auto label_room = ImGui::GetFontSize() + cyui::dp(4);
    const auto origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##comparison-map", {width, label_room * 2 + lane * 2 + gap});
    const bool hovered = ImGui::IsItemHovered();
    auto* list = ImGui::GetWindowDrawList();
    const auto& p = cyui::palette();
    const float top = origin.y + label_room;
    const float bottom = top + lane + gap;
    const auto x_of = [&](double seconds) { return origin.x + static_cast<float>(seconds / longest) * width; };
    list->AddText({origin.x, origin.y}, p.textDim, tr("Active recording").c_str());
    list->AddText({origin.x, bottom + lane + cyui::dp(2)}, p.textDim, tr("Compared recording").c_str());
    list->AddRectFilled({origin.x, top}, {x_of(reference_length), top + lane}, p.bg0, cyui::dp(2));
    list->AddRectFilled({origin.x, bottom}, {x_of(compared_length), bottom + lane}, p.bg0, cyui::dp(2));
    const auto aligned_colour = cyui::categorical(2);
    std::string tip;
    const auto mouse = ImGui::GetIO().MousePos;
    for (const auto& span : report.aligned) {
        const auto a0 = x_of(static_cast<double>(span.reference.begin) / reference_rate);
        const auto a1 = x_of(static_cast<double>(span.reference.end) / reference_rate);
        const auto b0 = x_of(static_cast<double>(span.compared.begin) / compared_rate);
        const auto b1 = x_of(static_cast<double>(span.compared.end) / compared_rate);
        list->AddRectFilled({a0, top}, {std::max(a1, a0 + 1), top + lane}, cyui::alpha(aligned_colour, 0.8F));
        list->AddRectFilled({b0, bottom}, {std::max(b1, b0 + 1), bottom + lane}, cyui::alpha(aligned_colour, 0.8F));
        list->AddQuadFilled({a0, top + lane}, {a1, top + lane}, {b1, bottom}, {b0, bottom}, cyui::alpha(aligned_colour, 0.18F));
        if (hovered && mouse.y > top && mouse.y < bottom + lane && ((mouse.x >= a0 && mouse.x <= a1) || (mouse.x >= b0 && mouse.x <= b1))) {
            tip = tr("Aligned passages") + "\n" + detail::range_text(span.reference, reference_rate) + "  ↔  "
                + detail::range_text(span.compared, compared_rate) + "\n" + tr("Correlation") + " " + fixed(span.correlation, 3);
        }
    }
    for (const auto& change : report.changes) {
        const auto colour = change.kind == ComparisonChangeKind::missing ? p.warning
            : change.kind == ComparisonChangeKind::added ? p.info : p.error;
        const char* kind = change.kind == ComparisonChangeKind::missing ? "Missing" : change.kind == ComparisonChangeKind::added ? "Added" : "Repeated";
        const auto mark = [&](const FrameRange& frames, int rate, float y) {
            const auto x0 = x_of(static_cast<double>(frames.begin) / rate);
            const auto x1 = std::max(x0 + cyui::dp(2), x_of(static_cast<double>(frames.end) / rate));
            list->AddRectFilled({x0, y - cyui::dp(3)}, {x1, y + lane + cyui::dp(3)}, colour, cyui::dp(2));
            if (hovered && mouse.x >= x0 - 2 && mouse.x <= x1 + 2 && mouse.y >= y - 4 && mouse.y <= y + lane + 4) {
                tip = tr(kind) + "\n" + detail::range_text(frames, rate);
            }
        };
        if (change.reference) mark(*change.reference, reference_rate, top);
        if (change.compared) mark(*change.compared, compared_rate, bottom);
    }
    if (!tip.empty()) ImGui::SetTooltip("%s", tip.c_str());
    // Legend.
    const std::pair<ImU32, const char*> legend[]{{aligned_colour, "Aligned passages"}, {p.warning, "Missing"}, {p.info, "Added"},
        {p.error, "Repeated"}};
    for (std::size_t i = 0; i < std::size(legend); ++i) {
        if (i) ImGui::SameLine(0, cyui::dp(14));
        cyui::colourChip(("##legend" + std::to_string(i)).c_str(), legend[i].first, cyui::dp(10, 10));
        ImGui::SameLine(0, cyui::dp(4));
        cyui::textDim("%s", tr(legend[i].second).c_str());
    }
}

void comparison_detail(const Detail& d, const RecordedComparison& record) {
    const auto* other = detail::find_source(d.document, record.compared.source_sha256);
    if (cyui::beginProperties("##alignment")) {
        field("Compared recording", other ? path_text(other->path.filename()) : detail::short_hash(record.compared.source_sha256));
        field("Offset (s)", number(record.report.initial_offset_seconds));
        field("Aligned passages", std::to_string(record.report.aligned.size()));
        cyui::endProperties();
    }
    const auto compared_rate = record.report.compared_sample_rate;
    if (record.report.aligned.empty()) {
        cyui::callout(cyui::Tone::info, tr("No common passage was found: the comparison is inconclusive.").c_str());
    } else {
        comparison_map(record);
    }
    if (!record.report.changes.empty()) {
        cyui::sectionTitle(tr("Changes").c_str());
        table("##changes", std::array{"Type", "Active recording", "Compared recording", ""}, record.report.changes,
            [&d, compared_rate](const ComparisonChange& row, int) {
                const char* kind = row.kind == ComparisonChangeKind::missing ? "Missing" : row.kind == ComparisonChangeKind::added ? "Added" : "Repeated";
                cell_tone(tr(kind), cyui::Tone::warning);
                cell(d.range(row.reference));
                cell(row.compared ? detail::range_text(*row.compared, compared_rate) : std::string(absent));
                ImGui::TableNextColumn();
                if (row.reference) d.go_to(*row.reference);
            });
    }
    if (!record.report.aligned.empty()) {
        cyui::sectionTitle(tr("Aligned passages").c_str());
        table("##aligned", std::array{"Active recording", "Compared recording", "Correlation", ""}, record.report.aligned,
            [&d, compared_rate](const AlignedAudioSpan& row, int) {
                cell(d.range(row.reference));
                cell(detail::range_text(row.compared, compared_rate));
                cell(fixed(row.correlation, 3));
                ImGui::TableNextColumn();
                d.go_to(row.reference);
            });
    }
}

void mp3_profile(const Mp3StreamProfile& stream) {
    constexpr const char* versions[]{"MPEG-1", "MPEG-2", "MPEG-2.5"};
    const auto version = static_cast<std::size_t>(stream.version);
    field("MPEG version", version < std::size(versions) ? versions[version] : absent);
    field("MPEG audio frames", std::to_string(stream.audio_frames));
    field("Seek header", stream.seek_header);
    std::string rates;
    for (const auto& [rate, count] : stream.bitrate_histogram_kbps) {
        if (!rates.empty()) rates += ", ";
        rates += std::to_string(rate) + " kbit/s × " + std::to_string(count);
    }
    field("Bit rates", rates);
    field("ID3v2 bytes", std::to_string(stream.id3v2_bytes));
    field("ID3v1 tag", tr(stream.has_id3v1 ? "Present" : "Absent"));
    if (stream.unparsed_prefix_bytes || stream.unparsed_suffix_bytes) {
        field("Unparsed bytes", std::to_string(stream.unparsed_prefix_bytes) + " + " + std::to_string(stream.unparsed_suffix_bytes));
    }
    field_mono("MPEG audio SHA-256", stream.mpeg_audio_sha256);
}

void encoding_detail(const Detail&, const RecordedEncodingInspection& record) {
    std::visit([](const auto& result) {
        using T = std::decay_t<decltype(result)>;
        if constexpr (std::is_same_v<T, WaveContainerInspection>) {
            if (cyui::beginProperties("##encoding")) {
                const auto container = result.structure.container;
                field("Container", container == WaveContainer::bw64 ? "BW64" : container == WaveContainer::rf64 ? "RF64" : "RIFF");
                field("Declared bytes", std::to_string(result.structure.declared_file_size));
                field("Trailing bytes", std::to_string(result.structure.trailing_bytes));
                cyui::endProperties();
            }
            if (result.structure.trailing_bytes) {
                cyui::callout(cyui::Tone::warning, tr("Data follows the declared end of the file. It can come from an edit or appended content.").c_str());
            }
            table("##chunks", std::array{"Chunk", "Offset", "Size"}, result.structure.chunks, [](const RiffChunk& chunk, int) {
                cell(chunk.id);
                cell(std::to_string(chunk.data_offset));
                cell(format_bytes(chunk.size));
            });
            for (std::size_t i = 0; i < result.bext.size(); ++i) {
                const cyui::ItemScope scope(i);
                const auto& bext = result.bext[i];
                cyui::sectionTitle(tr("Broadcast Wave metadata").c_str());
                if (cyui::beginProperties("##bext")) {
                    field("Version", std::to_string(bext.version));
                    field("Description", bext.description);
                    field("Originator", bext.originator);
                    field("Originator reference", bext.originator_reference);
                    field("Origination date", bext.origination_date + " " + bext.origination_time);
                    field("Time reference (samples)", std::to_string(bext.time_reference_samples));
                    if (bext.loudness && bext.loudness->integrated_lufs) field("Integrated loudness", number(*bext.loudness->integrated_lufs) + " LUFS");
                    field("Coding history", bext.coding_history);
                    cyui::endProperties();
                }
            }
        } else if constexpr (std::is_same_v<T, Mp3EncodingInspection>) {
            constexpr std::array findings{"Inconclusive", "No early cutoff", "Early cutoff"};
            const auto finding = static_cast<std::size_t>(result.bandwidth_finding);
            if (result.bandwidth_finding == Mp3BandwidthFinding::early_cutoff) {
                cyui::callout(cyui::Tone::warning, tr("The spectrum stops well below the Nyquist frequency: the audio may have been encoded at a lower quality before.").c_str());
            }
            if (cyui::beginProperties("##encoding")) {
                field("Bandwidth finding", tr(finding < findings.size() ? findings[finding] : "Unavailable"));
                field("Cutoff", result.cutoff_hz ? detail::hz(*result.cutoff_hz) : std::string(absent));
                field("Cutoff drop (dB)", number(result.cutoff_drop_db));
                if (result.spectral_error) field("Diagnostic", *result.spectral_error);
                mp3_profile(result.stream);
                cyui::endProperties();
            }
        } else {
            constexpr std::array relationships{"Inconclusive", "Identical MPEG audio", "Matching content, different encoding"};
            const auto relationship = static_cast<std::size_t>(result.relationship);
            cyui::callout(result.relationship == Mp3EncodingRelationship::identical_mpeg_audio ? cyui::Tone::success : cyui::Tone::info,
                tr(relationship < relationships.size() ? relationships[relationship] : "Unavailable").c_str());
            if (cyui::beginProperties("##encoding")) {
                field("Reference coverage", fixed(result.reference_coverage * 100, 1) + " %");
                field("Compared coverage", fixed(result.examined_coverage * 100, 1) + " %");
                cyui::endProperties();
            }
        }
    }, record.report);
}

void lsb_detail(const Detail&, const RecordedLsbInspection& record) {
    if (cyui::beginProperties("##lsb")) {
        field("PCM depth (bits)", std::to_string(record.report.bits_per_sample));
        frame_field("Frame range", record.report.frames);
        cyui::endProperties();
    }
    table("##lsb-bits", std::array{"Channel", "Ones", "Transitions", "Chi-square"}, record.report.channels, [](const LsbChannelStats& row, int i) {
        const auto total = row.zero_bits + row.one_bits;
        cell(std::to_string(i + 1));
        cell(total ? fixed(100.0 * static_cast<double>(row.one_bits) / static_cast<double>(total), 2) + " %" : std::string(absent));
        cell(total > 1 ? fixed(100.0 * static_cast<double>(row.transitions) / static_cast<double>(total - 1), 2) + " %" : std::string(absent));
        cell(number(row.chi_square_balance));
    });
    cyui::textFaint("%s", tr("Natural recordings usually show about 50 % ones and 50 % transitions in the last bit.").c_str());
}

void enf_detail(const Detail& d, const RecordedEnfAnalysis& record) {
    const auto& report = record.report;
    if (report.match) {
        cyui::callout(cyui::Tone::info, (tr("Best match with the reference") + ": " + tr("Correlation") + " "
            + fixed(report.match->correlation, 3) + ", " + std::to_string(report.match->matched_points) + " " + tr("points")).c_str());
    } else {
        cyui::callout(cyui::Tone::neutral, tr("No reliable match with the reference.").c_str());
    }
    const auto rate = report.sample_rate > 0 ? report.sample_rate : d.rate;
    std::vector<cyui::Point> trace;
    for (const auto& point : report.trace) {
        trace.push_back({rate > 0 ? static_cast<double>(point.center_frame) / rate : static_cast<double>(point.center_frame),
            point.frequency_hz.value_or(std::numeric_limits<double>::quiet_NaN())});
    }
    std::vector<cyui::Point> reference;
    if (report.match && !report.trace.empty() && rate > 0) {
        const auto cadence = record.reference.cadence_seconds;
        const auto first = static_cast<double>(report.trace.front().center_frame) / rate;
        for (std::size_t i = report.match->reference_offset; i < record.reference.frequencies_hz.size(); ++i) {
            const auto t = first + static_cast<double>(i - report.match->reference_offset) * cadence;
            if (t > trace.back().x) break;
            reference.push_back({t, record.reference.frequencies_hz[i].value_or(std::numeric_limits<double>::quiet_NaN())});
        }
    }
    if (!trace.empty()) {
        double low = std::numeric_limits<double>::infinity();
        double high = -low;
        for (const auto& series : {std::cref(trace), std::cref(reference)}) {
            for (const auto& point : series.get()) {
                if (std::isfinite(point.y)) {
                    low = std::min(low, point.y);
                    high = std::max(high, point.y);
                }
            }
        }
        if (!(high > low)) {
            low = record.options.trace.nominal_hz - record.options.trace.search_radius_hz;
            high = record.options.trace.nominal_hz + record.options.trace.search_radius_hz;
        }
        const auto margin = (high - low) * 0.1;
        auto& state = plot_state(d, {{{trace.front().x, std::max(trace.back().x, trace.front().x + 1)}, false}, {{low - margin, high + margin}, false}});
        std::array<cyui::PlotSeries, 2> series;
        series[0].id = 1;
        series[0].label = "ENF";
        series[0].points = trace;
        series[0].colorIndex = 0;
        series[1].id = 2;
        series[1].label = "Reference";
        series[1].points = reference;
        series[1].colorIndex = 3;
        cyui::PlotOptions options;
        options.formatX = [](double t) { return format_time(t); };
        options.formatY = [](double f) { return fixed(f, 3) + " Hz"; };
        cyui::plot("##enf", state, {series.data(), reference.empty() ? 1U : 2U}, {0, cyui::dp(220)}, options);
    }
    if (cyui::beginProperties("##enf-options")) {
        field("Nominal frequency", detail::hz(record.options.trace.nominal_hz));
        field("Reference cadence (s)", number(record.reference.cadence_seconds));
        cyui::endProperties();
    }
}

void dtmf_detail(const Detail& d, const RecordedDtmfAnalysis& record) {
    if (record.report.events.empty()) {
        cyui::callout(cyui::Tone::neutral, tr("No DTMF tone was detected.").c_str());
        return;
    }
    std::string symbols;
    for (const auto& event : record.report.events) symbols.push_back(event.symbol);
    {
        const cyui::ScopedFont mono(cyui::monoFont(), 1.6F);
        ImGui::TextUnformatted(symbols.c_str());
    }
    table("##dtmf-events", std::array{"Symbol", "Time", "Pair energy fraction", ""}, record.report.events, [&d](const DtmfEvent& row, int) {
        cell(std::string(1, row.symbol));
        cell(d.range(row.frames));
        cell(fixed(row.pair_energy_fraction, 3));
        ImGui::TableNextColumn();
        d.go_to(row.frames);
    });
}

void c2pa_detail(const Detail&, const RecordedC2paVerification& verification) {
    constexpr std::array captions{"Unavailable", "Manifest missing", "Invalid manifest", "Valid, untrusted", "Valid, trusted"};
    const auto status = static_cast<std::size_t>(verification.status);
    const auto tone = verification.status == ProvenanceStatus::valid_trusted ? cyui::Tone::success
        : verification.status == ProvenanceStatus::invalid ? cyui::Tone::error
        : verification.status == ProvenanceStatus::valid_untrusted ? cyui::Tone::warning : cyui::Tone::neutral;
    cyui::callout(tone, tr(status < captions.size() ? captions[status] : "Unavailable").c_str());
    if (!cyui::beginProperties("##provenance")) return;
    if (verification.origin) field("Origin", tr(*verification.origin == ProvenanceOrigin::embedded ? "Embedded" : "Sidecar"));
    if (verification.active_manifest) field("Manifest", *verification.active_manifest);
    if (verification.signer) {
        field("Signer", verification.signer->common_name.value_or(absent));
        field("Issuer", verification.signer->issuer.value_or(absent));
        if (verification.signer->signing_time) field("Signing time", *verification.signer->signing_time);
        if (verification.signer->algorithm) field("Algorithm", *verification.signer->algorithm);
    }
    if (verification.sidecar) {
        field("Sidecar", path_text(verification.sidecar->relative_path));
        field_mono("Sidecar SHA-256", verification.sidecar->sha256);
    }
    field("SDK version", verification.sdk_version);
    cyui::endProperties();
}

void speech_detail(const Detail& d, const RecordedSpeechDetection& record) {
    constexpr std::array captions{"Inconclusive", "Lower score", "Higher score", "Watermark present", "Watermark absent"};
    const auto assessment = static_cast<std::size_t>(record.result.assessment);
    const auto tone = record.result.assessment == ModelAssessment::higher_score ? cyui::Tone::warning
        : record.result.assessment == ModelAssessment::lower_score ? cyui::Tone::success : cyui::Tone::neutral;
    cyui::callout(tone, tr(assessment < captions.size() ? captions[assessment] : "Unavailable").c_str());
    if (record.result.score) {
        const auto score = std::clamp(*record.result.score, 0.0, 1.0);
        cyui::progressBar(static_cast<float>(score), {-1, 0}, (tr("Score") + " " + fixed(*record.result.score, 3)).c_str(),
            score >= record.thresholds.higher ? cyui::Tone::warning : score <= record.thresholds.lower ? cyui::Tone::success : cyui::Tone::info);
    }
    ImGui::PushTextWrapPos(0);
    cyui::textFaint("%s", tr("The score is an indication from a model, not a proof. Interpret it with the other findings.").c_str());
    ImGui::PopTextWrapPos();
    if (cyui::beginProperties("##speech")) {
        field("Lower threshold", number(record.thresholds.lower));
        field("Higher threshold", number(record.thresholds.higher));
        field("Model", record.model_id + " " + record.model_version);
        field_mono("Model SHA-256", record.model_sha256);
        field("ONNX Runtime", record.onnx_runtime_version);
        cyui::endProperties();
    }
    for (const auto& diagnostic : record.result.diagnostics) cyui::textDim("%s", diagnostic.c_str());
    table("##speech-segments", std::array{"Time", "Score", ""}, record.result.segments, [&d](const ScoredSegment& row, int) {
        cell(d.range(row.frames));
        cell(fixed(row.score, 3));
        ImGui::TableNextColumn();
        d.go_to(row.frames);
    });
}

void excerpt_detail(const CaseExcerpt& record) {
    if (!cyui::beginProperties("##excerpt")) return;
    field("File", path_text(record.relative_path));
    field("Size", format_bytes(record.byte_size));
    field("Sample rate (Hz)", std::to_string(record.sample_rate));
    field("Channels", detail::channel_text(record.slice.channel));
    field_mono("SHA-256", record.sha256);
    cyui::endProperties();
}

void filtered_excerpt_detail(const RecordedFilteredExcerpt& record) {
    if (!cyui::beginProperties("##excerpt")) return;
    field("File", path_text(record.relative_path));
    field("Band", detail::hz(record.band.low_hz) + " – " + detail::hz(record.band.high_hz));
    field("Sample rate (Hz)", std::to_string(record.sample_rate));
    field_mono("SHA-256", record.sha256);
    cyui::endProperties();
}

const AnalyzerVersion* analyzer_of(const CaseDocument& d, const ResultRef& ref) {
    switch (ref.kind) {
    case ResultKind::analysis: return &d.analyses[ref.index].analyzer;
    case ResultKind::channel_stats: return &d.channel_stats[ref.index].analyzer;
    case ResultKind::discontinuities: return &d.discontinuity_inspections[ref.index].analyzer;
    case ResultKind::comparison: return &d.comparisons[ref.index].analyzer;
    case ResultKind::encoding: return &d.encoding_inspections[ref.index].analyzer;
    case ResultKind::lsb: return &d.lsb_inspections[ref.index].analyzer;
    case ResultKind::enf: return &d.enf_analyses[ref.index].analyzer;
    case ResultKind::dtmf: return &d.dtmf_analyses[ref.index].analyzer;
    case ResultKind::speech: return &d.speech_detections[ref.index].analyzer;
    case ResultKind::filtered_excerpt: return &d.filtered_excerpts[ref.index].analyzer;
    case ResultKind::excerpt: return d.excerpts[ref.index].derivation ? &d.excerpts[ref.index].derivation->analyzer : nullptr;
    case ResultKind::plugin: return &d.plugin_analyses[ref.index].analyzer;
    case ResultKind::processed_excerpt: return &d.processed_excerpts[ref.index].analyzer;
    case ResultKind::c2pa: return nullptr;
    }
    return nullptr;
}

} // namespace

namespace detail {

void draw_result_detail(const CaseDocument& document, const ResultRef& ref, DetailContext context) {
    const cyui::ScopedID scope(ref.id.c_str());
    const Detail d{document, ref, context, sample_rate_of(document, ref.source, ref.stream)};
    // Header: what, on which file, which range.
    cyui::heading(detail::result_title(ref).c_str(), 2);
    if (!ref.summary.empty()) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        cyui::badge(ref.summary.c_str(), ref.tone);
    }
    if (cyui::beginProperties("##result-header", 110)) {
        const auto* source = find_source(document, ref.source);
        field("Source", source ? path_text(source->path.filename()) : short_hash(ref.source));
        if (ref.frames) time_field("Range", *ref.frames, d.rate);
        if (const auto* analyzer = analyzer_of(document, ref)) {
            field("Analyzer", analyzer->id + " r" + std::to_string(analyzer->revision) + "  ·  " + analyzer->library_version);
        }
        field_mono("Identifier", ref.id);
        if (context.data) {
            if (const auto* replay = find_replay(context.data->replay, ref.id)) {
                cyui::property(tr("Verification").c_str());
                status_badge(replay_status_label(replay->status), replay_status_tone(replay->status));
                if (!replay->detail.empty()) cyui::tooltip(replay->detail.c_str());
            }
        }
        cyui::endProperties();
    }
    if (context.state && context.data && context.data->document == &document && context.requests) {
        const auto& excluded = document.report.excluded_results;
        bool included = std::ranges::find(excluded, ref.id) == excluded.end();
        const cyui::ScopedDisabled disabled(context.data->busy);
        if (cyui::toggleSwitch(label("Include in the report").c_str(), &included)) {
            auto report = document.report;
            if (included) std::erase(report.excluded_results, ref.id);
            else report.excluded_results.push_back(ref.id);
            context.requests->emplace_back(EditCase{document.title, document.information, std::move(report)});
        }
        ImGui::SameLine();
    }
    if (d.interactive() && ref.frames && ref.frames->end > ref.frames->begin) {
        if (cyui::iconTextButton(cyui::icon::audio, label("Show in signal").c_str(), cyui::Variant::outline)) {
            focus_range(*context.state, *context.data, *ref.frames, *context.requests);
        }
    } else if (context.state && context.data && context.data->source && context.data->source->sha256 != ref.source
        && find_source(document, ref.source)) {
        const cyui::ScopedDisabled disabled(context.data->busy);
        if (cyui::iconTextButton(cyui::icon::openFile, label("Open its source").c_str(), cyui::Variant::outline)) {
            context.requests->emplace_back(SelectSource{ref.source});
        }
    }
    cyui::divider(6);
    switch (ref.kind) {
    case ResultKind::analysis: analysis_detail(d, document.analyses[ref.index]); break;
    case ResultKind::channel_stats: channel_stats_detail(d, document.channel_stats[ref.index]); break;
    case ResultKind::discontinuities: discontinuity_detail(d, document.discontinuity_inspections[ref.index]); break;
    case ResultKind::comparison: comparison_detail(d, document.comparisons[ref.index]); break;
    case ResultKind::encoding: encoding_detail(d, document.encoding_inspections[ref.index]); break;
    case ResultKind::lsb: lsb_detail(d, document.lsb_inspections[ref.index]); break;
    case ResultKind::enf: enf_detail(d, document.enf_analyses[ref.index]); break;
    case ResultKind::dtmf: dtmf_detail(d, document.dtmf_analyses[ref.index]); break;
    case ResultKind::c2pa: c2pa_detail(d, document.c2pa_verifications[ref.index]); break;
    case ResultKind::speech: speech_detail(d, document.speech_detections[ref.index]); break;
    case ResultKind::excerpt: excerpt_detail(document.excerpts[ref.index]); break;
    case ResultKind::filtered_excerpt: filtered_excerpt_detail(document.filtered_excerpts[ref.index]); break;
    case ResultKind::plugin: plugin_result_detail(document, document.plugin_analyses[ref.index], context); break;
    case ResultKind::processed_excerpt: processed_detail(document, document.processed_excerpts[ref.index], context); break;
    }
}

void results_page(WorkbenchState& state, const WorkbenchData& data, std::vector<Request>& requests) {
    if (!data.document || result_count(*data.document) == 0) {
        cyui::emptyState(tr("No recorded results").c_str(),
            tr(data.busy ? "The analysis is running. Its result will appear here." : "Run an analysis from the Signal page, or a quick triage from the Overview.").c_str(),
            cyui::icon::list);
        return;
    }
    const auto& document = *data.document;
    const auto results = collect_results(document);
    const auto avail = ImGui::GetContentRegionAvail();
    const auto list_width = std::clamp(avail.x * 0.42F, cyui::dp(340), cyui::dp(560));
    const bool side = avail.x > cyui::dp(860);

    ImGui::BeginChild("##result-list", {side ? list_width : 0, side ? 0 : avail.y * 0.45F});
    {
        const auto filter_width = ImGui::GetContentRegionAvail().x * 0.55F;
        ImGui::SetNextItemWidth(filter_width);
        input_text("##result-filter", state.result_filter, tr("Filter results…").c_str());
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        const auto current = state.result_kind == 0 ? tr("All kinds") : tr(result_kind_label(static_cast<ResultKind>(state.result_kind - 1)));
        if (ImGui::BeginCombo("##result-kind", current.c_str())) {
            if (ImGui::Selectable(label("All kinds").c_str(), state.result_kind == 0)) state.result_kind = 0;
            for (int i = 0; i < result_kind_count; ++i) {
                if (ImGui::Selectable(label(result_kind_label(static_cast<ResultKind>(i))).c_str(), state.result_kind == i + 1)) state.result_kind = i + 1;
            }
            ImGui::EndCombo();
        }
    }
    cyui::TextFilter filter;
    filter.query = state.result_filter;
    constexpr auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY
        | ImGuiTableFlags_SizingStretchProp;
    // Without a valid selection, show the most recent result.
    if (std::ranges::none_of(results, [&](const ResultRef& ref) { return ref.id == state.selected_result; })) {
        state.selected_result = results.back().id;
    }
    const ResultRef* selected = nullptr;
    if (ImGui::BeginTable("##results", data.replay ? 4 : 3, flags)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(label("Result").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.9F);
        ImGui::TableSetupColumn(label("Range").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.3F);
        ImGui::TableSetupColumn(label("Summary").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.5F);
        if (data.replay) ImGui::TableSetupColumn(label("Verification").c_str(), ImGuiTableColumnFlags_WidthStretch, 0.8F);
        ImGui::TableHeadersRow();
        for (const auto& ref : results) {
            if (state.result_kind && static_cast<int>(ref.kind) != state.result_kind - 1) continue;
            const auto title = detail::result_title(ref);
            if (!filter.matches(title, ref.summary + " " + ref.id)) continue;
            const bool is_selected = state.selected_result == ref.id;
            if (is_selected) selected = &ref;
            const cyui::ScopedID id(ref.id.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto row = (cyui::iconsAvailable() && ref.icon && *ref.icon ? std::string(ref.icon) + "  " : std::string()) + title + "###row";
            if (ImGui::Selectable(row.c_str(), is_selected, ImGuiSelectableFlags_SpanAllColumns)) {
                state.selected_result = ref.id;
                selected = &ref;
            }
            ImGui::TableNextColumn();
            const auto rate = sample_rate_of(document, ref.source, ref.stream);
            cyui::textDim("%s", ref.frames ? range_text(*ref.frames, rate).c_str() : tr("Whole file").c_str());
            ImGui::TableNextColumn();
            if (ref.tone == cyui::Tone::neutral) cyui::textDim("%s", ref.summary.c_str());
            else cyui::textColoured(cyui::toneColour(ref.tone), "%s", ref.summary.c_str());
            if (std::ranges::find(document.report.excluded_results, ref.id) != document.report.excluded_results.end()) {
                cyui::textFaint("%s", tr("Not in the report").c_str());
            }
            if (data.replay) {
                ImGui::TableNextColumn();
                if (const auto* replay = find_replay(data.replay, ref.id)) {
                    cyui::textColoured(cyui::toneColour(replay_status_tone(replay->status)), "%s", tr(replay_status_label(replay->status)).c_str());
                } else {
                    cyui::textFaint("%s", absent);
                }
            }
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    if (side) ImGui::SameLine();
    ImGui::BeginChild("##result-detail", {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    if (!selected) {
        // Keep a selection when the filter hides it.
        for (const auto& ref : results) {
            if (ref.id == state.selected_result) selected = &ref;
        }
    }
    if (!selected) {
        cyui::emptyState(tr("No result selected").c_str(), tr("Select a result in the list to see its details and charts.").c_str(),
            cyui::icon::view);
    } else {
        draw_result_detail(document, *selected, {&state, &data, &requests});
    }
    ImGui::EndChild();
}

void integrity_page(WorkbenchState&, const WorkbenchData& data, std::vector<Request>& requests) {
    if (!data.document || (data.document->sources.empty() && result_count(*data.document) == 0)) {
        cyui::emptyState(tr("Nothing to verify yet").c_str(), tr("Open evidence and record analyses, then verify the case here.").c_str(),
            cyui::icon::lock);
        return;
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cyui::dp(760));
    cyui::textDim("%s", tr("Verification recomputes the SHA-256 of every evidence file and replays every recorded analysis with "
        "the saved parameters. A matching replay shows that the results can be reproduced from the unmodified evidence.").c_str());
    ImGui::PopTextWrapPos();
    cyui::space(4);
    {
        const cyui::ScopedDisabled disabled(data.busy);
        if (cyui::iconTextButton(cyui::icon::refresh, label(data.replay ? "Verify again" : "Verify the case").c_str(), cyui::Variant::primary)) {
            requests.emplace_back(FileAction::replay_case);
        }
        ImGui::SameLine();
        if (cyui::iconTextButton(cyui::icon::exportFile, label("Export HTML report…").c_str())) requests.emplace_back(FileAction::export_html);
        ImGui::SameLine();
        const cyui::ScopedDisabled no_replay(!data.replay);
        if (cyui::iconTextButton(cyui::icon::exportFile, label("Export replay JSON…").c_str())) requests.emplace_back(FileAction::export_json);
    }
    cyui::space(6);
    if (cyui::beginSection(tr("Report contents").c_str())) {
        const auto& document = *data.document;
        auto report = document.report;
        bool changed = false;
        {
            const cyui::ScopedDisabled disabled(data.busy);
            changed |= cyui::toggleSwitch(label("Include the annotations").c_str(), &report.include_annotations);
            changed |= cyui::toggleSwitch(label("Include the analysis history").c_str(), &report.include_history);
        }
        if (changed) requests.emplace_back(EditCase{document.title, document.information, report});
        const auto excluded = document.report.excluded_results.size();
        const auto text = std::to_string(result_count(document) - excluded) + " / " + std::to_string(result_count(document)) + " "
            + tr("results included. Choose them with Include in the report on the Results page.");
        ImGui::PushTextWrapPos(0);
        cyui::textDim("%s", text.c_str());
        cyui::textFaint("%s", tr("Omitted results stay in the case and in the verification; the report says how many were left out.").c_str());
        ImGui::PopTextWrapPos();
        cyui::endSection();
    }
    if (!data.replay) {
        cyui::callout(cyui::Tone::info, tr("The case has not been verified since it was opened or changed.").c_str());
        return;
    }
    draw_replay("replay", *data.replay);
}

} // namespace detail

void draw_source(const char* id, const SourceFile& source) {
    const cyui::ScopedID scope(id);
    if (cyui::beginCard("##source-card", tr("Source file").c_str())) {
        if (cyui::beginProperties("##file-details", 130)) {
            field("File", path_text(source.path.filename()));
            field("Folder", path_text(source.path.parent_path()));
            field_mono("SHA-256", source.sha256);
            field("Size", format_bytes(source.byte_size) + "  (" + std::to_string(source.byte_size) + " " + tr("bytes") + ")");
            field("Container", source.media.container);
            field("Duration", source.media.duration_seconds ? format_time(*source.media.duration_seconds) : std::string(absent));
            if (source.media.bit_rate) field("Bit rate", std::to_string(*source.media.bit_rate / 1000) + " kbit/s");
            cyui::endProperties();
        }
        tags("file-tags", "Metadata", source.media.tags);
        for (const auto& track : source.media.audio_tracks) {
            const cyui::ScopedID track_scope(track.stream_index);
            const auto title = tr("Audio stream") + " " + std::to_string(track.stream_index) + "  ·  " + track.codec + "###track";
            if (!ImGui::TreeNodeEx(title.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen)) continue;
            if (cyui::beginProperties("##track-details", 130)) {
                field("Sample rate (Hz)", std::to_string(track.sample_rate));
                const bool layout = !track.channel_layout.empty() && track.channel_layout.find("channel") == std::string::npos;
                field("Channels", std::to_string(track.channels) + (layout ? "  (" + track.channel_layout + ")" : ""));
                if (track.bits_per_sample) field("PCM depth (bits)", std::to_string(*track.bits_per_sample));
                if (track.bit_rate) field("Bit rate", std::to_string(*track.bit_rate / 1000) + " kbit/s");
                if (track.start_seconds) field("Start (s)", number(track.start_seconds));
                field("Duration", track.duration_seconds ? format_time(*track.duration_seconds) : std::string(absent));
                cyui::endProperties();
            }
            tags("track-tags", "Metadata", track.tags);
            ImGui::TreePop();
        }
    }
    cyui::endCard();
}

void draw_results(const char* id, const CaseDocument& document) {
    const cyui::ScopedID panel_id(id);
    const auto results = detail::collect_results(document);
    for (const auto& ref : results) {
        const cyui::ScopedID row(ref.id.c_str());
        const auto title = detail::result_title(ref) + "  ·  " + ref.summary + "###result";
        if (!ImGui::CollapsingHeader(title.c_str())) continue;
        detail::draw_result_detail(document, ref, {});
        cyui::space(6);
    }
    if (!document.history.empty() && ImGui::CollapsingHeader(label("Processing log").c_str())) {
        for (std::size_t i = 0; i < document.history.size(); ++i) {
            const cyui::ItemScope scope(i);
            const auto& entry = document.history[i];
            cyui::textDim("%s   %s", entry.timestamp_utc.c_str(), entry.operation.c_str());
        }
    }
    if (results.empty() && document.history.empty()) {
        cyui::emptyState(tr("No recorded results").c_str(), tr("Run an analysis and record its results in the case.").c_str());
    }
}

void draw_replay(const char* id, const CaseReplayReport& replay) {
    const cyui::ScopedID scope(id);
    std::size_t verified = 0;
    for (const auto& file : replay.files) verified += file.status == CaseFileStatus::verified;
    std::size_t matched = 0;
    for (const auto& analysis : replay.analyses) matched += analysis.status == CaseReplayStatus::matched;
    cyui::callout(replay.matches_recorded ? cyui::Tone::success : cyui::Tone::error,
        tr(replay.matches_recorded ? "Replay matches the case" : "Replay requires review").c_str());
    const auto summary = std::to_string(verified) + " / " + std::to_string(replay.files.size()) + " " + tr("files verified")
        + "   ·   " + std::to_string(matched) + " / " + std::to_string(replay.analyses.size()) + " " + tr("analyses reproduced");
    cyui::textDim("%s", summary.c_str());

    cyui::sectionTitle(tr("File verification").c_str());
    table("##files", std::array{"Status", "Kind", "File", "Expected SHA-256", "Observed SHA-256"}, replay.files,
        [](const CaseFileVerification& file, int) {
            cell_tone(tr(file_status(file.status)), file_tone(file.status));
            if (!file.detail.empty()) cyui::tooltip(file.detail.c_str());
            cell(tr(file_kind(file.kind)));
            cell(path_text(file.path));
            cell(detail::short_hash(file.expected_sha256));
            if (ImGui::IsItemHovered()) cyui::tooltip(file.expected_sha256.c_str());
            cell(file.actual_sha256 ? detail::short_hash(*file.actual_sha256) : std::string(absent));
            if (file.actual_sha256 && ImGui::IsItemHovered()) cyui::tooltip(file.actual_sha256->c_str());
        });

    cyui::sectionTitle(tr("Replayed analyses").c_str());
    for (std::size_t i = 0; i < replay.analyses.size(); ++i) {
        const cyui::ItemScope row_id(i);
        const auto& result = replay.analyses[i];
        const auto status = tr(detail::replay_status_label(result.status));
        const auto title = status + "   ·   " + result.analyzer + "   ·   " + result.id + "###analysis";
        const bool open = result.status != CaseReplayStatus::matched && (!result.detail.empty() || !result.differences.empty());
        {
            const cyui::ScopedColor colour(ImGuiCol_Text, cyui::toneColour(detail::replay_status_tone(result.status)));
            if (!ImGui::TreeNodeEx(title.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth | (open ? ImGuiTreeNodeFlags_DefaultOpen : 0))) continue;
        }
        if (cyui::beginProperties("##analysis-status")) {
            field("Analyzer", result.analyzer);
            if (result.input) field("Input", tr(*result.input == ReplayInput::source ? "Source" : "Excerpt"));
            if (!result.detail.empty()) field("Diagnostic", result.detail);
            cyui::endProperties();
        }
        table("##differences", std::array{"Field", "Recorded", "Recalculated", "Tolerance"}, result.differences,
            [](const auto& row, int) {
                cell(row.field);
                cell(row.recorded_value);
                cell(row.recalculated_value);
                cell(row.tolerance ? number(row.tolerance) : tr("Exact"));
            });
        ImGui::TreePop();
    }
}

} // namespace cy::audio::ui
