#include "panels.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <type_traits>

namespace cy::audio::ui {

namespace {

constexpr std::array<ToolInfo, 15> catalog{{
    {Tool::signal_preview, "Signal preview", "Signal", "Records the waveform, the average spectrum and the spectrogram of the range in the case.",
        cyui::icon::audio, ToolScope::selection, true, true, false, false, {}, false},
    {Tool::spectral_peaks, "Spectral peaks", "Signal", "Lists the strongest frequency peaks of the range, optionally inside a band.",
        cyui::icon::equalizer, ToolScope::selection, true, true, true, false, {}, false},
    {Tool::welch, "Welch power spectral density", "Signal", "Averages the power spectral density over the range to reveal stable tones and the noise floor.",
        cyui::icon::equalizer, ToolScope::selection, true, true, false, false, {}, false},
    {Tool::channel_stats, "Channel statistics", "Signal", "Measures the peak, RMS, DC offset and full-scale samples of every decoded channel.",
        cyui::icon::grid, ToolScope::selection, false, false, false, false, {}, false},
    {Tool::anomalies, "Signal anomalies", "Signal", "Scans for silences, clipping, abrupt level or spectral changes and persistent tones.",
        cyui::icon::warning, ToolScope::selection, true, false, false, false, {}, false},
    {Tool::discontinuities, "Discontinuities", "Edits and integrity", "Looks for timestamp gaps and abrupt signal changes that can reveal cuts or insertions.",
        cyui::icon::trim, ToolScope::from_start, false, false, false, false, {}, false},
    {Tool::comparison, "Recording comparison", "Edits and integrity", "Aligns the active recording with a second recording and lists missing, added or repeated passages.",
        cyui::icon::connect, ToolScope::from_start, true, false, false, false, ToolInput::comparison, true},
    {Tool::lsb, "Least significant bits", "Edits and integrity", "Counts the least significant bits of integer PCM samples to reveal padding or hidden data.",
        cyui::icon::code, ToolScope::selection, false, false, false, false, {}, false},
    {Tool::container_encoding, "Container and encoding", "Container and provenance", "Inspects the WAV or BWF structure, or the MP3 stream and its encoder cutoff. With a second recording, compares two MP3 encodings.",
        cyui::icon::document, ToolScope::whole_file, false, false, false, false, ToolInput::comparison, false},
    {Tool::c2pa, "C2PA provenance", "Container and provenance", "Verifies the C2PA content credentials embedded in the file or supplied as a sidecar manifest.",
        cyui::icon::lock, ToolScope::whole_file, false, false, false, false, ToolInput::c2pa_sidecar, false},
    {Tool::enf, "Electrical network frequency", "Content", "Traces the mains hum frequency and matches it against a reference log to date the recording.",
        cyui::icon::power, ToolScope::selection, true, false, false, false, ToolInput::enf_reference, true},
    {Tool::dtmf, "DTMF tones", "Content", "Detects telephone keypad tones and decodes the dialled symbols.",
        cyui::icon::keyboard, ToolScope::selection, true, false, false, false, {}, false},
    {Tool::synthetic_speech, "Synthetic speech", "Content", "Scores the range with the AASIST model for indications of synthetic speech.",
        cyui::icon::microphone, ToolScope::selection, true, false, false, false, {}, false},
    {Tool::filtered_excerpt, "Filtered excerpt", "Excerpts", "Exports a band-pass filtered WAV of the range into the case folder.",
        cyui::icon::exportFile, ToolScope::selection, true, false, true, true, {}, false},
    {Tool::channel_excerpt, "Channel excerpt", "Excerpts", "Exports the selected channel or mix of the range as a WAV into the case folder.",
        cyui::icon::exportFile, ToolScope::selection, true, false, false, false, {}, false},
}};

} // namespace

std::span<const ToolInfo> tool_catalog() noexcept {
    return catalog;
}

const ToolInfo& tool_info(Tool tool) noexcept {
    for (const auto& info : catalog) {
        if (info.tool == tool) return info;
    }
    return catalog.front();
}

const char* page_label(Page page) noexcept {
    switch (page) {
    case Page::overview: return "Overview";
    case Page::signal: return "Signal";
    case Page::results: return "Results";
    case Page::annotations: return "Annotations";
    case Page::integrity: return "Integrity";
    }
    return "Overview";
}

const char* page_icon(Page page) noexcept {
    switch (page) {
    case Page::overview: return cyui::icon::home;
    case Page::signal: return cyui::icon::audio;
    case Page::results: return cyui::icon::list;
    case Page::annotations: return cyui::icon::tag;
    case Page::integrity: return cyui::icon::lock;
    }
    return cyui::icon::home;
}

std::size_t result_count(const CaseDocument& d) noexcept {
    return d.analyses.size() + d.channel_stats.size() + d.discontinuity_inspections.size() + d.comparisons.size()
        + d.encoding_inspections.size() + d.lsb_inspections.size() + d.enf_analyses.size() + d.dtmf_analyses.size()
        + d.c2pa_verifications.size() + d.speech_detections.size() + d.excerpts.size() + d.filtered_excerpts.size()
        + d.plugin_analyses.size() + d.processed_excerpts.size();
}

std::string format_time(double seconds, bool hours) {
    if (!std::isfinite(seconds)) return detail::absent;
    const bool negative = seconds < 0;
    auto milliseconds = static_cast<std::uint64_t>(std::llround(std::abs(seconds) * 1000.0));
    const auto ms = milliseconds % 1000;
    milliseconds /= 1000;
    const auto s = milliseconds % 60;
    milliseconds /= 60;
    const auto m = hours ? milliseconds % 60 : milliseconds;
    const auto h = milliseconds / 60;
    char text[48];
    if (hours || h > 0) {
        std::snprintf(text, sizeof(text), "%s%llu:%02llu:%02llu.%03llu", negative ? "-" : "",
            static_cast<unsigned long long>(h), static_cast<unsigned long long>(m % 60),
            static_cast<unsigned long long>(s), static_cast<unsigned long long>(ms));
    } else {
        std::snprintf(text, sizeof(text), "%s%02llu:%02llu.%03llu", negative ? "-" : "",
            static_cast<unsigned long long>(m), static_cast<unsigned long long>(s), static_cast<unsigned long long>(ms));
    }
    return text;
}

std::string format_frames_as_time(std::uint64_t frame, int sample_rate) {
    if (sample_rate <= 0) return std::to_string(frame);
    return format_time(static_cast<double>(frame) / sample_rate);
}

std::string format_bytes(std::uint64_t bytes) {
    constexpr const char* units[]{"B", "KB", "MB", "GB", "TB"};
    auto value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1000 && unit + 1 < std::size(units)) {
        value /= 1000;
        ++unit;
    }
    char text[32];
    if (unit == 0) std::snprintf(text, sizeof(text), "%llu B", static_cast<unsigned long long>(bytes));
    else std::snprintf(text, sizeof(text), "%.2f %s", value, units[unit]);
    return text;
}

Progress Progress::snapshot(const OperationProgress& progress) {
    return {progress.stage, progress.unit, progress.completed, progress.total, std::string(progress.item)};
}

OverviewBuilder::OverviewBuilder(int sample_rate, std::size_t budget) : budget_(std::max<std::size_t>(budget, 64)) {
    result_.sample_rate = sample_rate;
    // Start at 5 ms per point; the builder halves its resolution whenever the budget is reached.
    result_.frames_per_point = std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::max(sample_rate, 1)) / 200);
}

void OverviewBuilder::flush() {
    if (!pending_) return;
    result_.peaks.push_back(current_);
    pending_ = 0;
    if (result_.peaks.size() < budget_) return;
    // Merge neighbouring points: the envelope keeps every extreme at half the resolution.
    std::vector<cyui::Peak> merged;
    merged.reserve(result_.peaks.size() / 2 + 1);
    for (std::size_t i = 0; i < result_.peaks.size(); i += 2) {
        auto peak = result_.peaks[i];
        if (i + 1 < result_.peaks.size()) {
            peak.minimum = std::min(peak.minimum, result_.peaks[i + 1].minimum);
            peak.maximum = std::max(peak.maximum, result_.peaks[i + 1].maximum);
        }
        merged.push_back(peak);
    }
    result_.peaks = std::move(merged);
    result_.frames_per_point *= 2;
}

void OverviewBuilder::add(std::span<const float> mono) {
    for (const auto sample : mono) {
        const auto value = std::isfinite(sample) ? sample : 0.0F;
        if (!pending_) current_ = {value, value};
        else {
            current_.minimum = std::min(current_.minimum, value);
            current_.maximum = std::max(current_.maximum, value);
        }
        ++result_.frames;
        // A trailing partial point after a merge keeps the old width; it is completed at the new width.
        if (++pending_ >= result_.frames_per_point) flush();
    }
}

SignalOverview OverviewBuilder::finish() {
    flush();
    return std::move(result_);
}

namespace detail {

const char* tool_label(Tool tool) noexcept {
    return tool_info(tool).label;
}

std::string number(double value) {
    if (!std::isfinite(value)) return std::isnan(value) ? absent : (value > 0 ? "+inf" : "-inf");
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.6g", value);
    return buffer;
}

std::string number(std::optional<double> value) {
    return value ? number(*value) : absent;
}

std::string fixed(double value, int decimals) {
    if (!std::isfinite(value)) return number(value);
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "%.*f", std::clamp(decimals, 0, 9), value);
    return buffer;
}

std::string hz(double value) {
    if (!std::isfinite(value)) return absent;
    char text[32];
    if (std::abs(value) >= 1000) std::snprintf(text, sizeof(text), "%.3g kHz", value / 1000);
    else std::snprintf(text, sizeof(text), "%.4g Hz", value);
    return text;
}

std::string dbfs(double linear) {
    if (!std::isfinite(linear)) return absent;
    if (linear <= 0) return "-inf dBFS";
    return fixed(20 * std::log10(linear), 1) + " dBFS";
}

std::string range_text(FrameRange frames, int sample_rate) {
    if (sample_rate <= 0) return std::to_string(frames.begin) + " – " + std::to_string(frames.end);
    if (frames.begin == frames.end) return format_frames_as_time(frames.begin, sample_rate);
    return format_frames_as_time(frames.begin, sample_rate) + " – " + format_frames_as_time(frames.end, sample_rate);
}

std::string range_text(const std::optional<FrameRange>& frames, int sample_rate) {
    return frames ? range_text(*frames, sample_rate) : tr("Whole track");
}

std::string short_hash(std::string_view sha256) {
    if (sha256.size() <= 16) return std::string(sha256);
    return std::string(sha256.substr(0, 8)) + "…" + std::string(sha256.substr(sha256.size() - 8));
}

std::string path_text(const std::filesystem::path& path) {
    const auto bytes = path.u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::string channel_text(const ChannelSelection& channel) {
    switch (channel.mode) {
    case ChannelMode::single: return tr("Channel") + " " + std::to_string(channel.channel + 1);
    case ChannelMode::average: return tr("Mix to mono");
    case ChannelMode::difference:
        return tr("Channel") + " " + std::to_string(channel.channel + 1) + " − " + std::to_string(channel.other_channel + 1);
    }
    return absent;
}

const AudioTrack* find_track(const SourceFile& source, int stream) noexcept {
    for (const auto& track : source.media.audio_tracks) {
        if (track.stream_index == stream) return &track;
    }
    return nullptr;
}

const SourceFile* find_source(const CaseDocument& document, std::string_view sha256) noexcept {
    for (const auto& source : document.sources) {
        if (source.sha256 == sha256) return &source;
    }
    return nullptr;
}

int sample_rate_of(const CaseDocument& document, std::string_view sha256, int stream) noexcept {
    const auto* source = find_source(document, sha256);
    const auto* track = source ? find_track(*source, stream) : nullptr;
    if (!track && source && !source->media.audio_tracks.empty()) track = &source->media.audio_tracks.front();
    return track ? track->sample_rate : 0;
}

const char* result_kind_label(ResultKind kind) noexcept {
    switch (kind) {
    case ResultKind::analysis: return "Signal measurements";
    case ResultKind::channel_stats: return "Channel statistics";
    case ResultKind::discontinuities: return "Discontinuities";
    case ResultKind::comparison: return "Recording comparison";
    case ResultKind::encoding: return "Container and encoding";
    case ResultKind::lsb: return "Least significant bits";
    case ResultKind::enf: return "Electrical network frequency";
    case ResultKind::dtmf: return "DTMF tones";
    case ResultKind::c2pa: return "C2PA provenance";
    case ResultKind::speech: return "Synthetic speech";
    case ResultKind::excerpt: return "Excerpts";
    case ResultKind::filtered_excerpt: return "Filtered excerpts";
    case ResultKind::plugin: return "Plugin analyses";
    case ResultKind::processed_excerpt: return "Processed excerpts";
    }
    return "Unavailable";
}

namespace {

const char* provenance_label(ProvenanceStatus status) {
    switch (status) {
    case ProvenanceStatus::unavailable: return "Unavailable";
    case ProvenanceStatus::missing: return "Manifest missing";
    case ProvenanceStatus::invalid: return "Invalid manifest";
    case ProvenanceStatus::valid_untrusted: return "Valid, untrusted";
    case ProvenanceStatus::valid_trusted: return "Valid, trusted";
    }
    return "Unavailable";
}

const char* assessment_label(ModelAssessment value) {
    switch (value) {
    case ModelAssessment::inconclusive: return "Inconclusive";
    case ModelAssessment::lower_score: return "Lower score";
    case ModelAssessment::higher_score: return "Higher score";
    case ModelAssessment::watermark_present: return "Watermark present";
    case ModelAssessment::watermark_absent: return "Watermark absent";
    }
    return "Unavailable";
}

std::string count_text(std::size_t count, const char* one, const char* many) {
    return std::to_string(count) + " " + tr(count == 1 ? one : many);
}

void analysis_entry(const RecordedAnalysis& record, ResultRef& ref) {
    ref.frames = record.slice.frames;
    ref.source = record.slice.source_sha256;
    ref.stream = record.slice.stream_index;
    std::visit([&](const auto& value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, SignalStats>) {
            ref.title = "Signal statistics";
            ref.icon = cyui::icon::grid;
            ref.summary = tr("Peak") + " " + dbfs(value.peak) + "  ·  RMS " + dbfs(value.rms);
            if (value.full_scale_samples) ref.tone = cyui::Tone::warning;
        } else if constexpr (std::is_same_v<T, Spectrum>) {
            const bool welch = value.scale == SpectralScale::power_density;
            ref.title = welch ? "Welch power spectral density" : "Spectrum";
            ref.icon = cyui::icon::equalizer;
            ref.summary = tr("Resolution") + " " + hz(value.bin_width_hz);
        } else if constexpr (std::is_same_v<T, Spectrogram>) {
            ref.title = "Spectrogram";
            ref.icon = cyui::icon::equalizer;
            ref.summary = std::to_string(value.window_start_frames.size()) + " × " + std::to_string(value.bins_per_frame)
                + " · " + hz(value.bin_width_hz);
        } else if constexpr (std::is_same_v<T, std::vector<WaveformPoint>>) {
            ref.title = "Waveform";
            ref.icon = cyui::icon::audio;
            ref.summary = count_text(value.size(), "block", "blocks");
        } else if constexpr (std::is_same_v<T, SpectralPeaksReport>) {
            ref.title = "Spectral peaks";
            ref.icon = cyui::icon::equalizer;
            if (value.peaks.empty()) ref.summary = tr("No peak found");
            else ref.summary = tr("Strongest") + " " + hz(value.peaks.front().frequency_hz);
        } else {
            ref.title = "Signal anomalies";
            ref.icon = cyui::icon::warning;
            ref.summary = count_text(value.size(), "finding", "findings");
            ref.tone = value.empty() ? cyui::Tone::success : cyui::Tone::warning;
        }
    }, record.measurements);
}

void encoding_entry(const RecordedEncodingInspection& record, ResultRef& ref) {
    std::visit([&](const auto& value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, WaveContainerInspection>) {
            const auto container = value.structure.container;
            ref.summary = std::string(container == WaveContainer::bw64 ? "BW64" : container == WaveContainer::rf64 ? "RF64" : "RIFF")
                + " · " + count_text(value.structure.chunks.size(), "chunk", "chunks");
            if (!value.bext.empty()) ref.summary += " · BWF";
            if (value.structure.trailing_bytes) {
                ref.summary += " · " + tr("Trailing bytes");
                ref.tone = cyui::Tone::warning;
            }
        } else if constexpr (std::is_same_v<T, Mp3EncodingInspection>) {
            ref.summary = "MP3 · " + count_text(value.stream.audio_frames, "frame", "frames");
            if (value.bandwidth_finding == Mp3BandwidthFinding::early_cutoff) {
                ref.summary += " · " + tr("Early cutoff");
                ref.tone = cyui::Tone::warning;
            } else if (value.bandwidth_finding == Mp3BandwidthFinding::no_early_cutoff) {
                ref.summary += " · " + tr("No early cutoff");
            }
        } else {
            constexpr const char* relationships[]{"Inconclusive", "Identical MPEG audio", "Matching content, different encoding"};
            const auto index = static_cast<std::size_t>(value.relationship);
            ref.summary = tr(index < std::size(relationships) ? relationships[index] : "Unavailable");
            ref.tone = value.relationship == Mp3EncodingRelationship::identical_mpeg_audio ? cyui::Tone::success : cyui::Tone::info;
        }
    }, record.report);
}

} // namespace

std::vector<ResultRef> collect_results(const CaseDocument& d) {
    std::vector<ResultRef> results;
    results.reserve(result_count(d));
    const auto add = [&](ResultKind kind, std::size_t index, const std::string& id, const char* title, const char* icon) -> ResultRef& {
        auto& ref = results.emplace_back();
        ref.kind = kind;
        ref.index = index;
        ref.id = id;
        ref.title = title;
        ref.icon = icon;
        return ref;
    };
    for (std::size_t i = 0; i < d.analyses.size(); ++i) {
        analysis_entry(d.analyses[i], add(ResultKind::analysis, i, d.analyses[i].id, "", ""));
    }
    for (std::size_t i = 0; i < d.channel_stats.size(); ++i) {
        const auto& r = d.channel_stats[i];
        auto& ref = add(ResultKind::channel_stats, i, r.id, "Channel statistics", cyui::icon::grid);
        ref.source = r.source_sha256;
        ref.stream = r.stream_index;
        ref.frames = r.frames;
        double peak = 0;
        std::uint64_t clipped = 0;
        for (const auto& channel : r.channels) {
            peak = std::max(peak, channel.peak);
            clipped += channel.full_scale_samples;
        }
        ref.summary = count_text(r.channels.size(), "channel", "channels") + " · " + tr("Peak") + " " + dbfs(peak);
        if (clipped) {
            ref.summary += " · " + count_text(clipped, "clipped sample", "clipped samples");
            ref.tone = cyui::Tone::warning;
        }
    }
    for (std::size_t i = 0; i < d.discontinuity_inspections.size(); ++i) {
        const auto& r = d.discontinuity_inspections[i];
        auto& ref = add(ResultKind::discontinuities, i, r.id, "Discontinuities", cyui::icon::trim);
        ref.source = r.source_sha256;
        ref.stream = r.options.decode.stream_index.value_or(0);
        ref.frames = FrameRange{0, r.report.source.frames_decoded};
        ref.summary = count_text(r.report.events.size(), "event", "events");
        ref.tone = r.report.events.empty() ? cyui::Tone::success : cyui::Tone::warning;
    }
    for (std::size_t i = 0; i < d.comparisons.size(); ++i) {
        const auto& r = d.comparisons[i];
        auto& ref = add(ResultKind::comparison, i, r.id, "Recording comparison", cyui::icon::connect);
        ref.source = r.reference.source_sha256;
        ref.stream = r.reference.decode.stream_index.value_or(0);
        ref.frames = FrameRange{0, r.reference.frames_decoded};
        if (r.report.aligned.empty()) {
            ref.summary = tr("No alignment found");
            ref.tone = cyui::Tone::info;
        } else {
            ref.summary = count_text(r.report.changes.size(), "change", "changes");
            if (r.report.initial_offset_seconds) ref.summary += " · " + tr("Offset") + " " + fixed(*r.report.initial_offset_seconds, 3) + " s";
            ref.tone = r.report.changes.empty() ? cyui::Tone::success : cyui::Tone::warning;
        }
    }
    for (std::size_t i = 0; i < d.encoding_inspections.size(); ++i) {
        const auto& r = d.encoding_inspections[i];
        auto& ref = add(ResultKind::encoding, i, r.id, "Container and encoding", cyui::icon::document);
        ref.source = r.source_sha256;
        encoding_entry(r, ref);
    }
    for (std::size_t i = 0; i < d.lsb_inspections.size(); ++i) {
        const auto& r = d.lsb_inspections[i];
        auto& ref = add(ResultKind::lsb, i, r.id, "Least significant bits", cyui::icon::code);
        ref.source = r.source_sha256;
        ref.frames = r.report.frames;
        ref.summary = std::to_string(r.report.bits_per_sample) + " bits · " + count_text(r.report.channels.size(), "channel", "channels");
    }
    for (std::size_t i = 0; i < d.enf_analyses.size(); ++i) {
        const auto& r = d.enf_analyses[i];
        auto& ref = add(ResultKind::enf, i, r.id, "Electrical network frequency", cyui::icon::power);
        ref.source = r.slice.source_sha256;
        ref.stream = r.slice.stream_index;
        ref.frames = r.slice.frames;
        ref.summary = count_text(r.report.trace.size(), "point", "points");
        if (r.report.match) {
            ref.summary += " · " + tr("Correlation") + " " + fixed(r.report.match->correlation, 3);
            ref.tone = cyui::Tone::info;
        } else {
            ref.summary += " · " + tr("No reference match");
        }
    }
    for (std::size_t i = 0; i < d.dtmf_analyses.size(); ++i) {
        const auto& r = d.dtmf_analyses[i];
        auto& ref = add(ResultKind::dtmf, i, r.id, "DTMF tones", cyui::icon::keyboard);
        ref.source = r.slice.source_sha256;
        ref.stream = r.slice.stream_index;
        ref.frames = r.slice.frames;
        if (r.report.events.empty()) ref.summary = tr("No tone detected");
        else {
            std::string symbols;
            for (const auto& event : r.report.events) symbols.push_back(event.symbol);
            if (symbols.size() > 24) symbols = symbols.substr(0, 24) + "…";
            ref.summary = symbols;
            ref.tone = cyui::Tone::info;
        }
    }
    for (std::size_t i = 0; i < d.c2pa_verifications.size(); ++i) {
        const auto& r = d.c2pa_verifications[i];
        auto& ref = add(ResultKind::c2pa, i, r.id, "C2PA provenance", cyui::icon::lock);
        ref.source = r.source_sha256;
        ref.summary = tr(provenance_label(r.status));
        ref.tone = r.status == ProvenanceStatus::valid_trusted ? cyui::Tone::success
            : r.status == ProvenanceStatus::invalid ? cyui::Tone::error
            : r.status == ProvenanceStatus::valid_untrusted ? cyui::Tone::warning : cyui::Tone::neutral;
    }
    for (std::size_t i = 0; i < d.speech_detections.size(); ++i) {
        const auto& r = d.speech_detections[i];
        auto& ref = add(ResultKind::speech, i, r.id, "Synthetic speech", cyui::icon::microphone);
        ref.source = r.slice.source_sha256;
        ref.stream = r.slice.stream_index;
        ref.frames = r.slice.frames;
        ref.summary = tr(assessment_label(r.result.assessment));
        if (r.result.score) ref.summary += " · " + tr("Score") + " " + fixed(*r.result.score, 3);
        ref.tone = r.result.assessment == ModelAssessment::higher_score ? cyui::Tone::warning
            : r.result.assessment == ModelAssessment::lower_score ? cyui::Tone::success : cyui::Tone::neutral;
    }
    for (std::size_t i = 0; i < d.excerpts.size(); ++i) {
        const auto& r = d.excerpts[i];
        auto& ref = add(ResultKind::excerpt, i, r.id, "Channel excerpt", cyui::icon::exportFile);
        ref.source = r.slice.source_sha256;
        ref.stream = r.slice.stream_index;
        ref.frames = r.slice.frames;
        ref.summary = "WAV · " + format_bytes(r.byte_size);
    }
    for (std::size_t i = 0; i < d.filtered_excerpts.size(); ++i) {
        const auto& r = d.filtered_excerpts[i];
        auto& ref = add(ResultKind::filtered_excerpt, i, r.id, "Filtered excerpt", cyui::icon::exportFile);
        ref.source = r.slice.source_sha256;
        ref.stream = r.slice.stream_index;
        ref.frames = r.slice.frames;
        ref.summary = hz(r.band.low_hz) + " – " + hz(r.band.high_hz);
    }
    for (std::size_t i = 0; i < d.plugin_analyses.size(); ++i) {
        const auto& r = d.plugin_analyses[i];
        auto& ref = add(ResultKind::plugin, i, r.id, "Plugin analysis", cyui::icon::library);
        ref.title_text = r.plugin_label.empty() ? r.plugin_id : r.plugin_label;
        ref.source = r.slice.source_sha256;
        ref.stream = r.slice.stream_index;
        if (r.slice.frames.end > r.slice.frames.begin) ref.frames = r.slice.frames;
        const auto warnings = std::ranges::count_if(r.result.events, [](const PluginEvent& e) { return e.severity == EventSeverity::warning; });
        if (!r.result.events.empty()) ref.summary = count_text(r.result.events.size(), "event", "events");
        else if (!r.result.metrics.empty()) {
            const auto& metric = r.result.metrics.front();
            ref.summary = plugin_text(metric.label.empty() ? metric.id : metric.label) + " " + number(metric.value)
                + (metric.unit.empty() ? "" : " " + metric.unit);
        }
        if (warnings) ref.tone = cyui::Tone::warning;
    }
    for (std::size_t i = 0; i < d.processed_excerpts.size(); ++i) {
        const auto& r = d.processed_excerpts[i];
        auto& ref = add(ResultKind::processed_excerpt, i, r.id, "Processed excerpt", cyui::icon::equalizer);
        ref.source = r.slice.source_sha256;
        ref.stream = r.slice.stream_index;
        ref.frames = r.slice.frames;
        ref.summary = count_text(r.chain.size(), "processing step", "processing steps");
    }
    return results;
}

const char* marker_label(MarkerKind kind) noexcept {
    switch (kind) {
    case MarkerKind::annotation: return "Annotation";
    case MarkerKind::finding: return "Signal anomaly";
    case MarkerKind::discontinuity: return "Discontinuity";
    case MarkerKind::dtmf: return "DTMF tone";
    case MarkerKind::comparison: return "Comparison change";
    case MarkerKind::speech: return "Speech score";
    case MarkerKind::plugin: return "Plugin event";
    }
    return "Annotation";
}

ImU32 marker_colour(MarkerKind kind) {
    const auto& p = cyui::palette();
    switch (kind) {
    case MarkerKind::annotation: return cyui::categorical(4);
    case MarkerKind::finding: return p.warning;
    case MarkerKind::discontinuity: return p.error;
    case MarkerKind::dtmf: return p.success;
    case MarkerKind::comparison: return cyui::categorical(7);
    case MarkerKind::speech: return cyui::categorical(9);
    case MarkerKind::plugin: return cyui::categorical(6);
    }
    return p.info;
}

std::vector<Marker> collect_markers(const CaseDocument& d, std::string_view sha, int stream) {
    std::vector<Marker> markers;
    constexpr std::size_t limit = 20000;
    const auto push = [&](MarkerKind kind, FrameRange frames, std::string label, const std::string& id) {
        if (markers.size() < limit) markers.push_back({kind, frames, std::move(label), id});
    };
    for (const auto& a : d.annotations) {
        if (a.source_sha256 == sha && a.stream_index == stream) push(MarkerKind::annotation, a.frames, a.label, a.id);
    }
    constexpr const char* findings[]{"Silence", "Full scale", "Level jump", "Spectral change", "Persistent tone"};
    for (const auto& r : d.analyses) {
        if (r.slice.source_sha256 != sha || r.slice.stream_index != stream) continue;
        if (const auto* list = std::get_if<std::vector<Finding>>(&r.measurements)) {
            for (const auto& f : *list) {
                const auto index = static_cast<std::size_t>(f.kind);
                push(MarkerKind::finding, f.frames, tr(index < std::size(findings) ? findings[index] : "Unavailable"), r.id);
            }
        }
    }
    for (const auto& r : d.discontinuity_inspections) {
        if (r.source_sha256 != sha || r.options.decode.stream_index.value_or(stream) != stream) continue;
        for (const auto& e : r.report.events) {
            push(MarkerKind::discontinuity, {e.frame, e.frame}, tr(e.timestamp ? "Timestamp gap" : "Signal change"), r.id);
        }
    }
    for (const auto& r : d.dtmf_analyses) {
        if (r.slice.source_sha256 != sha || r.slice.stream_index != stream) continue;
        for (const auto& e : r.report.events) push(MarkerKind::dtmf, e.frames, std::string("DTMF ") + e.symbol, r.id);
    }
    constexpr const char* changes[]{"Missing", "Added", "Repeated"};
    for (const auto& r : d.comparisons) {
        if (r.reference.source_sha256 != sha) continue;
        for (const auto& c : r.report.changes) {
            if (!c.reference) continue;
            const auto index = static_cast<std::size_t>(c.kind);
            push(MarkerKind::comparison, *c.reference, tr(index < std::size(changes) ? changes[index] : "Unavailable"), r.id);
        }
    }
    for (const auto& r : d.speech_detections) {
        if (r.slice.source_sha256 != sha || r.slice.stream_index != stream) continue;
        if (r.result.assessment == ModelAssessment::higher_score) {
            push(MarkerKind::speech, r.slice.frames, tr("Higher score"), r.id);
        }
    }
    for (const auto& r : d.plugin_analyses) {
        if (r.slice.source_sha256 != sha || r.slice.stream_index != stream) continue;
        for (const auto& e : r.result.events) {
            // Informative events (speech segments, for example) would hide the others.
            if (e.severity == EventSeverity::info) continue;
            push(MarkerKind::plugin, e.frames, plugin_text(e.label.empty() ? e.kind : e.label), r.id);
        }
    }
    return markers;
}

const CaseAnalysisReplay* find_replay(const CaseReplayReport* replay, std::string_view id) noexcept {
    if (!replay) return nullptr;
    for (const auto& analysis : replay->analyses) {
        if (analysis.id == id) return &analysis;
    }
    return nullptr;
}

const char* replay_status_label(CaseReplayStatus status) noexcept {
    switch (status) {
    case CaseReplayStatus::matched: return "Matched";
    case CaseReplayStatus::mismatch: return "Mismatch";
    case CaseReplayStatus::blocked: return "Blocked";
    case CaseReplayStatus::unavailable: return "Unavailable";
    case CaseReplayStatus::error: return "Error";
    }
    return "Unavailable";
}

cyui::Tone replay_status_tone(CaseReplayStatus status) noexcept {
    switch (status) {
    case CaseReplayStatus::matched: return cyui::Tone::success;
    case CaseReplayStatus::mismatch: return cyui::Tone::error;
    case CaseReplayStatus::blocked: return cyui::Tone::warning;
    case CaseReplayStatus::unavailable: return cyui::Tone::neutral;
    case CaseReplayStatus::error: return cyui::Tone::error;
    }
    return cyui::Tone::neutral;
}

std::string stage_text(const Progress* value) {
    if (!value) return tr("Working");
    switch (value->stage) {
    case OperationStage::hashing: return tr("Calculating SHA-256");
    case OperationStage::decoding: return tr("Decoding audio");
    case OperationStage::analyzing: return tr("Analyzing signal");
    case OperationStage::verifying_files: return tr("Verifying evidence files");
    case OperationStage::replaying_analyses: return tr("Replaying analyses");
    case OperationStage::transferring_model: return tr("Transferring model");
    case OperationStage::reading_case: return tr("Reading case");
    case OperationStage::writing_case: return tr("Writing case");
    }
    return tr("Working");
}

float progress_fraction(const Progress* value) {
    if (!value || !value->total) return -1;
    if (!*value->total) return 1;
    return static_cast<float>(std::min(1., static_cast<double>(value->completed) / static_cast<double>(*value->total)));
}

std::string progress_count(const Progress* value) {
    if (!value) return {};
    if (value->unit == OperationUnit::bytes) {
        auto text = format_bytes(value->completed);
        if (value->total) text += " / " + format_bytes(*value->total);
        return text;
    }
    const char* units = "";
    switch (value->unit) {
    case OperationUnit::bytes: units = "bytes"; break;
    case OperationUnit::frames: units = "frames"; break;
    case OperationUnit::windows: units = "windows"; break;
    case OperationUnit::items: units = "items"; break;
    }
    auto text = std::to_string(value->completed);
    if (value->total) text += " / " + std::to_string(*value->total);
    return text + " " + tr(units);
}

void progress(const Progress* value) {
    const auto label = stage_text(value);
    cyui::textDim("%s", label.c_str());
    const auto count = progress_count(value);
    cyui::progressBar(progress_fraction(value), cyui::dp(-1, 0), count.empty() ? nullptr : count.c_str());
    if (value && !value->item.empty()) cyui::tooltip(value->item.c_str());
}

} // namespace detail
} // namespace cy::audio::ui
