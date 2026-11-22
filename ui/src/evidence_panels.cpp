#include "panels.hpp"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <type_traits>

namespace cy::audio::ui {
namespace detail {

void display(std::string_view text) {
    if (text.empty()) text = absent;
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
}

void field(const char* label, std::string_view value) {
    cyui::property(detail::tr(label).c_str());
    ImGui::PushTextWrapPos(0);
    display(value);
    ImGui::PopTextWrapPos();
}

void frame_field(const char* label, FrameRange frames) {
    field(label, std::to_string(frames.begin) + " – " + std::to_string(frames.end));
}

std::string path_text(const std::filesystem::path& path) {
    const auto bytes = path.u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

const char* tool_label(Tool tool) noexcept {
    switch (tool) {
    case Tool::signal_preview: return "Signal preview";
    case Tool::spectral_peaks: return "Spectral peaks";
    case Tool::welch: return "Welch power spectral density";
    case Tool::channel_stats: return "Channel statistics";
    case Tool::anomalies: return "Signal anomalies";
    case Tool::discontinuities: return "Discontinuities";
    case Tool::comparison: return "Recording comparison";
    case Tool::container_encoding: return "Container and encoding";
    case Tool::lsb: return "Least significant bits";
    case Tool::enf: return "Electrical network frequency";
    case Tool::dtmf: return "DTMF tones";
    case Tool::c2pa: return "C2PA provenance";
    case Tool::synthetic_speech: return "Synthetic speech";
    case Tool::filtered_excerpt: return "Filtered excerpt";
    case Tool::channel_excerpt: return "Channel excerpt";
    }
    return "Unavailable";
}

void progress(const Progress* value) {
    const char* caption = "Working";
    const char* units = "";
    float fraction = -1;
    std::string count;
    if (value) {
        switch (value->stage) {
        case OperationStage::hashing: caption = "Calculating SHA-256"; break;
        case OperationStage::decoding: caption = "Decoding audio"; break;
        case OperationStage::analyzing: caption = "Analyzing signal"; break;
        case OperationStage::verifying_files: caption = "Verifying evidence files"; break;
        case OperationStage::replaying_analyses: caption = "Replaying analyses"; break;
        case OperationStage::transferring_model: caption = "Transferring model"; break;
        case OperationStage::reading_case: caption = "Reading case"; break;
        case OperationStage::writing_case: caption = "Writing case"; break;
        }
        switch (value->unit) {
        case OperationUnit::bytes: units = "bytes"; break;
        case OperationUnit::frames: units = "frames"; break;
        case OperationUnit::windows: units = "windows"; break;
        case OperationUnit::items: units = "items"; break;
        }
        count = std::to_string(value->completed);
        if (value->total) {
            count += " / " + std::to_string(*value->total);
            fraction = *value->total ? static_cast<float>(std::min(1., static_cast<double>(value->completed) /
                static_cast<double>(*value->total))) : 1.F;
        }
        count += " " + detail::tr(units);
    }
    const auto label = detail::tr(caption);
    cyui::textDim("%s", label.c_str());
    cyui::progressBar(fraction, cyui::dp(-1, 0), count.empty() ? nullptr : count.c_str());
    if (value && !value->item.empty()) cyui::tooltip(value->item.c_str());
}

} // namespace detail
namespace {

using detail::absent;
using detail::display;
using detail::field;
using detail::frame_field;
using detail::path_text;
using detail::tool_label;

std::string number(double value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.10g", value);
    return buffer;
}

std::string number(std::optional<double> value) {
    return value ? number(*value) : absent;
}

std::string range_text(const std::optional<FrameRange>& frames) {
    return frames ? std::to_string(frames->begin) + " – " + std::to_string(frames->end) : absent;
}

void labels(const char* const* columns, int count) {
    for (int i = 0; i < count; ++i) ImGui::TableSetupColumn(detail::label(columns[i]).c_str());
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

template<class Row, std::size_t Columns>
void table(const char* id, const std::array<const char*, Columns>& columns, const std::vector<Row>& rows, auto render) {
    if (rows.empty()) return;
    constexpr auto flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame;
    if (!ImGui::BeginTable(id, static_cast<int>(Columns), flags)) return;
    labels(columns.data(), static_cast<int>(Columns));
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(std::min<std::size_t>(rows.size(), std::numeric_limits<int>::max())));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            ImGui::TableNextRow();
            render(rows[static_cast<std::size_t>(i)], i);
        }
    }
    ImGui::EndTable();
}

void tags(const char* id, const char* label, const Tags& values) {
    if (values.empty()) return;
    const cyui::ScopedID scope(id);
    if (!ImGui::TreeNode(detail::label(label).c_str())) return;
    if (cyui::beginProperties("##tags")) {
        for (const auto& [key, value] : values) {
            cyui::property(key.c_str());
            display(value);
        }
        cyui::endProperties();
    }
    ImGui::TreePop();
}

template<class T>
void group(const char* label, const std::vector<T>& records, auto render) {
    if (records.empty() || !ImGui::TreeNode(detail::label(label).c_str())) return;
    for (const auto& record : records) {
        const cyui::ScopedID scope(record.id.c_str());
        if (ImGui::TreeNodeEx("##record", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", record.id.c_str())) {
            render(record);
            ImGui::TreePop();
        }
    }
    ImGui::TreePop();
}

void stats_fields(const SignalStats& stats) {
    field("Frames", std::to_string(stats.frames));
    field("Peak", number(stats.peak));
    field("RMS", number(stats.rms));
    field("DC offset", number(stats.dc_offset));
    field("Full-scale samples", std::to_string(stats.full_scale_samples));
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

void analysis(const RecordedAnalysis& record) {
    if (cyui::beginProperties("##record-details")) {
        field("Analyzer", record.analyzer.id);
        frame_field("Frame range", record.slice.frames);
        std::visit([](const auto& result) {
            using T = std::decay_t<decltype(result)>;
            if constexpr (std::is_same_v<T, SignalStats>) stats_fields(result);
            else if constexpr (std::is_same_v<T, Spectrum> || std::is_same_v<T, Spectrogram>) {
                field("Frequency resolution (Hz)", number(result.bin_width_hz));
                field("Values", std::to_string(result.bins.size()));
            } else if constexpr (std::is_same_v<T, SpectralPeaksReport>) {
                field("Frequency resolution (Hz)", number(result.bin_width_hz));
                field("Low frequency (Hz)", number(result.band.low_hz));
                field("High frequency (Hz)", number(result.band.high_hz));
            } else if constexpr (std::is_same_v<T, std::vector<WaveformPoint>>) {
                field("Waveform blocks", std::to_string(result.size()));
            }
        }, record.measurements);
        cyui::endProperties();
    }
    if (const auto* findings = std::get_if<std::vector<Finding>>(&record.measurements)) {
        table("##findings", std::array{"Type", "Frame range", "Measurement"}, *findings, [](const auto& result, int) {
            cell(detail::tr(finding_label(result.kind)));
            cell(range_text(result.frames));
            cell(number(result.measurement) + " " + std::string(result.unit()));
        });
    }
    if (const auto* peaks = std::get_if<SpectralPeaksReport>(&record.measurements)) {
        table("##peaks", std::array{"Frequency (Hz)", "Level"}, peaks->peaks, [peaks](const auto& peak, int) {
            cell(number(peak.frequency_hz));
            cell(number(spectral_db(peak.value, peaks->scale)) + (peaks->scale == SpectralScale::amplitude ? " dBFS" : " dBFS/Hz"));
        });
    }
}

void file_digest(std::string_view id, std::string_view sha256, const std::filesystem::path& path) {
    field("Path", path_text(path));
    field("SHA-256", sha256);
    if (!id.empty()) field("Identifier", id);
}

void c2pa(const RecordedC2paVerification& verification) {
    constexpr std::array captions{"Unavailable", "Manifest missing", "Invalid manifest", "Valid, untrusted", "Valid, trusted"};
    const auto status = static_cast<std::size_t>(verification.status);
    if (!cyui::beginProperties("##provenance")) return;
    field("Status", detail::tr(status < captions.size() ? captions[status] : "Unavailable"));
    field("SDK version", verification.sdk_version);
    if (verification.active_manifest) field("Manifest", *verification.active_manifest);
    if (verification.signer) {
        field("Signer", verification.signer->common_name.value_or(absent));
        field("Issuer", verification.signer->issuer.value_or(absent));
    }
    if (verification.sidecar) file_digest({}, verification.sidecar->sha256, verification.sidecar->relative_path);
    cyui::endProperties();
}

void speech(const RecordedSpeechDetection& record) {
    constexpr std::array captions{"Inconclusive", "Lower score", "Higher score", "Watermark present", "Watermark absent"};
    const auto assessment = static_cast<std::size_t>(record.result.assessment);
    if (cyui::beginProperties("##speech")) {
        field("Model", record.model_id);
        field("Model version", record.model_version);
        field("SHA-256", record.model_sha256);
        field("Status", detail::tr(assessment < captions.size() ? captions[assessment] : "Unavailable"));
        field("Score", number(record.result.score));
        field("Lower threshold", number(record.thresholds.lower));
        field("Higher threshold", number(record.thresholds.higher));
        cyui::endProperties();
    }
    for (const auto& diagnostic : record.result.diagnostics) display(diagnostic);
    table("##speech-segments", std::array{"Frame range", "Score"}, record.result.segments, [](const auto& row, int) {
        cell(range_text(row.frames)); cell(number(row.score));
    });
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

const char* replay_status(CaseReplayStatus status) {
    switch (status) {
    case CaseReplayStatus::matched: return "Matched";
    case CaseReplayStatus::mismatch: return "Mismatch";
    case CaseReplayStatus::blocked: return "Blocked";
    case CaseReplayStatus::unavailable: return "Unavailable";
    case CaseReplayStatus::error: return "Error";
    }
    return "Unavailable";
}

void encoding(const RecordedEncodingInspection& record) {
    std::visit([](const auto& result) {
        using T = std::decay_t<decltype(result)>;
        if (cyui::beginProperties("##encoding")) {
            if constexpr (std::is_same_v<T, WaveContainerInspection>) {
                const auto container = result.structure.container;
                field("Container", container == WaveContainer::bw64 ? "BW64" : container == WaveContainer::rf64 ? "RF64" : "RIFF");
                field("Declared bytes", std::to_string(result.structure.declared_file_size));
                field("Trailing bytes", std::to_string(result.structure.trailing_bytes));
            } else if constexpr (std::is_same_v<T, Mp3EncodingInspection>) {
                field("MPEG audio frames", std::to_string(result.stream.audio_frames));
                field("MPEG audio SHA-256", result.stream.mpeg_audio_sha256);
                constexpr std::array findings{"Inconclusive", "No early cutoff", "Early cutoff"};
                const auto finding = static_cast<std::size_t>(result.bandwidth_finding);
                field("Bandwidth finding", detail::tr(finding < findings.size() ? findings[finding] : "Unavailable"));
                field("Cutoff (Hz)", number(result.cutoff_hz));
                field("Cutoff drop (dB)", number(result.cutoff_drop_db));
                if (result.spectral_error) field("Diagnostic", *result.spectral_error);
            } else {
                constexpr std::array relationships{"Inconclusive", "Identical MPEG audio", "Matching content, different encoding"};
                const auto relationship = static_cast<std::size_t>(result.relationship);
                field("Relationship", detail::tr(relationship < relationships.size() ? relationships[relationship] : "Unavailable"));
                field("Reference coverage", number(result.reference_coverage));
                field("Compared coverage", number(result.examined_coverage));
            }
            cyui::endProperties();
        }
        if constexpr (std::is_same_v<T, WaveContainerInspection>) {
            for (std::size_t i = 0; i < result.bext.size(); ++i) {
                const cyui::ItemScope scope(i);
                const auto& bext = result.bext[i];
                if (!ImGui::TreeNode(detail::label("Broadcast Wave metadata").c_str())) continue;
                if (cyui::beginProperties("##bext")) {
                    field("Version", std::to_string(bext.version));
                    field("Description", bext.description);
                    field("Originator", bext.originator);
                    field("Originator reference", bext.originator_reference);
                    field("Origination date", bext.origination_date);
                    field("Origination time", bext.origination_time);
                    field("Time reference (samples)", std::to_string(bext.time_reference_samples));
                    field("Coding history", bext.coding_history);
                    cyui::endProperties();
                }
                ImGui::TreePop();
            }
        }
    }, record.report);
}

} // namespace

void draw_source(const char* id, const SourceFile& source) {
    const cyui::ScopedID scope(id);
    cyui::sectionTitle(detail::tr("Source file").c_str());
    if (cyui::beginProperties("##file-details")) {
        file_digest({}, source.sha256, source.path);
        field("Container", source.media.container);
        field("Bytes", std::to_string(source.byte_size));
        field("Duration (s)", number(source.media.duration_seconds));
        if (source.media.bit_rate) field("Bit rate (bit/s)", std::to_string(*source.media.bit_rate));
        cyui::endProperties();
    }
    tags("file-tags", "Metadata", source.media.tags);
    cyui::sectionTitle(detail::tr("Audio streams").c_str());
    for (const auto& track : source.media.audio_tracks) {
        const cyui::ScopedID track_scope(track.stream_index);
        if (!ImGui::TreeNodeEx("##track", ImGuiTreeNodeFlags_SpanAvailWidth, "%d   ·   %s", track.stream_index, track.codec.c_str())) continue;
        if (cyui::beginProperties("##track-details")) {
            field("Sample rate (Hz)", std::to_string(track.sample_rate));
            field("Channels", std::to_string(track.channels));
            field("Channel layout", track.channel_layout);
            if (track.bits_per_sample) field("PCM depth (bits)", std::to_string(*track.bits_per_sample));
            if (track.bit_rate) field("Bit rate (bit/s)", std::to_string(*track.bit_rate));
            field("Start (s)", number(track.start_seconds));
            field("Duration (s)", number(track.duration_seconds));
            cyui::endProperties();
        }
        tags("track-tags", "Metadata", track.tags);
        ImGui::TreePop();
    }
}

void draw_results(const char* id, const CaseDocument& document) {
    const cyui::ScopedID panel_id(id);
    group("Signal measurements", document.analyses, analysis);
    group(tool_label(Tool::channel_stats), document.channel_stats, [](const auto& record) {
        if (cyui::beginProperties("##stats")) {
            frame_field("Frame range", record.frames);
            field("Clipping threshold", number(record.settings.full_scale_threshold));
            cyui::endProperties();
        }
        table("##channels", std::array{"Channel", "Peak", "RMS", "DC offset", "Full-scale samples"}, record.channels, [](const auto& row, int i) {
            cell(std::to_string(i + 1)); cell(number(row.peak)); cell(number(row.rms));
            cell(number(row.dc_offset)); cell(std::to_string(row.full_scale_samples));
        });
    });
    group(tool_label(Tool::discontinuities), document.discontinuity_inspections, [](const auto& record) {
        table("##discontinuities", std::array{"Frame", "Expected time (s)", "Observed time (s)", "Delta (s)", "Signal changes"},
            record.report.events, [](const auto& row, int) {
                cell(std::to_string(row.frame));
                cell(row.timestamp ? number(row.timestamp->expected_seconds) : absent);
                cell(row.timestamp ? number(row.timestamp->observed_seconds) : absent);
                cell(row.timestamp ? number(row.timestamp->delta_seconds) : absent);
                cell(row.signal ? std::to_string(row.signal->changes.size()) : absent);
            });
    });
    group(tool_label(Tool::comparison), document.comparisons, [](const auto& record) {
        if (cyui::beginProperties("##alignment")) {
            field("Offset (s)", number(record.report.initial_offset_seconds));
            cyui::endProperties();
        }
        table("##alignment-ranges", std::array{"Reference frames", "Compared frames", "Correlation"},
            record.report.aligned, [](const auto& row, int) {
                cell(range_text(row.reference)); cell(range_text(row.compared)); cell(number(row.correlation));
            });
        table("##changes", std::array{"Type", "Reference frames", "Compared frames", "Correlation"},
            record.report.changes, [](const auto& row, int) {
                cell(detail::tr(row.kind == ComparisonChangeKind::missing ? "Missing" : row.kind == ComparisonChangeKind::added ? "Added" : "Repeated"));
                cell(range_text(row.reference)); cell(range_text(row.compared)); cell(number(row.correlation));
            });
    });
    group(tool_label(Tool::container_encoding), document.encoding_inspections, encoding);
    group(tool_label(Tool::lsb), document.lsb_inspections, [](const auto& record) {
        if (cyui::beginProperties("##lsb")) {
            frame_field("Frame range", record.report.frames);
            field("PCM depth (bits)", std::to_string(record.report.bits_per_sample));
            cyui::endProperties();
        }
        table("##lsb-bits", std::array{"Channel", "Zeros", "Ones", "Transitions", "Chi-square"},
            record.report.channels, [](const auto& row, int i) {
                cell(std::to_string(i + 1)); cell(std::to_string(row.zero_bits)); cell(std::to_string(row.one_bits));
                cell(std::to_string(row.transitions)); cell(number(row.chi_square_balance));
            });
    });
    group(tool_label(Tool::enf), document.enf_analyses, [](const auto& record) {
        if (record.report.match && cyui::beginProperties("##reference")) {
            field("Reference offset", std::to_string(record.report.match->reference_offset));
            field("Matched points", std::to_string(record.report.match->matched_points));
            field("Correlation", number(record.report.match->correlation));
            cyui::endProperties();
        }
        table("##enf-points", std::array{"Frame", "Frequency (Hz)", "Prominence (dB)"}, record.report.trace, [](const auto& row, int) {
            cell(std::to_string(row.center_frame)); cell(number(row.frequency_hz)); cell(number(row.prominence_db));
        });
    });
    group(tool_label(Tool::dtmf), document.dtmf_analyses, [](const auto& record) {
        table("##dtmf-events", std::array{"Symbol", "Frame range", "Pair energy fraction"}, record.report.events, [](const auto& row, int) {
            cell(std::string(1, row.symbol)); cell(range_text(row.frames)); cell(number(row.pair_energy_fraction));
        });
    });
    group(tool_label(Tool::c2pa), document.c2pa_verifications, c2pa);
    group(tool_label(Tool::synthetic_speech), document.speech_detections, speech);
    group("Excerpts", document.excerpts, [](const auto& record) {
        if (!cyui::beginProperties("##excerpt")) return;
        file_digest({}, record.sha256, record.relative_path);
        frame_field("Frame range", record.slice.frames);
        cyui::endProperties();
    });
    group("Filtered excerpts", document.filtered_excerpts, [](const auto& record) {
        if (!cyui::beginProperties("##excerpt")) return;
        file_digest({}, record.sha256, record.relative_path);
        frame_field("Frame range", record.slice.frames);
        field("Low frequency (Hz)", number(record.band.low_hz));
        field("High frequency (Hz)", number(record.band.high_hz));
        cyui::endProperties();
    });
    if (!document.history.empty() && ImGui::TreeNode(detail::label("Processing log").c_str())) {
        for (std::size_t i = 0; i < document.history.size(); ++i) {
            const cyui::ItemScope scope(i);
            const auto& entry = document.history[i];
            if (!ImGui::TreeNodeEx("##entry", ImGuiTreeNodeFlags_SpanAvailWidth, "%s   ·   %s",
                    entry.timestamp_utc.c_str(), entry.operation.c_str())) continue;
            if (!entry.source_sha256.empty()) display(entry.source_sha256);
            tags("parameters", "Parameters", entry.parameters);
            ImGui::TreePop();
        }
        ImGui::TreePop();
    }
    if (document.analyses.empty() && document.channel_stats.empty() && document.discontinuity_inspections.empty()
        && document.comparisons.empty() && document.encoding_inspections.empty() && document.lsb_inspections.empty()
        && document.enf_analyses.empty() && document.dtmf_analyses.empty() && document.c2pa_verifications.empty()
        && document.speech_detections.empty() && document.excerpts.empty() && document.filtered_excerpts.empty()
        && document.history.empty()) {
        cyui::emptyState(detail::tr("No recorded results").c_str(), detail::tr("Run an analysis and record its results in the case.").c_str());
    }
}

void draw_replay(const char* id, const CaseReplayReport& replay) {
    const cyui::ScopedID scope(id);
    cyui::callout(replay.matches_recorded ? cyui::Tone::success : cyui::Tone::warning,
        detail::tr(replay.matches_recorded ? "Replay matches the case" : "Replay requires review").c_str());
    cyui::sectionTitle(detail::tr("File verification").c_str());
    for (std::size_t i = 0; i < replay.files.size(); ++i) {
        const cyui::ItemScope row_id(i);
        const auto& file = replay.files[i];
        const auto status = detail::tr(file_status(file.status));
        const auto name = path_text(file.path);
        if (!ImGui::TreeNodeEx("##file", ImGuiTreeNodeFlags_SpanAvailWidth, "%s   ·   %s", status.c_str(), name.c_str())) continue;
        if (cyui::beginProperties("##digests")) {
            field("Expected SHA-256", file.expected_sha256);
            field("Observed SHA-256", file.actual_sha256.value_or(absent));
            if (!file.detail.empty()) field("Diagnostic", file.detail);
            cyui::endProperties();
        }
        ImGui::TreePop();
    }
    cyui::sectionTitle(detail::tr("Replayed analyses").c_str());
    for (std::size_t i = 0; i < replay.analyses.size(); ++i) {
        const cyui::ItemScope row_id(i);
        const auto& result = replay.analyses[i];
        const auto status = detail::tr(replay_status(result.status));
        if (!ImGui::TreeNodeEx("##analysis", ImGuiTreeNodeFlags_SpanAvailWidth, "%s   ·   %s", status.c_str(), result.id.c_str())) continue;
        if (cyui::beginProperties("##analysis-status")) {
            field("Analyzer", result.analyzer);
            if (result.input) field("Input", detail::tr(*result.input == ReplayInput::source ? "Source" : "Excerpt"));
            if (!result.detail.empty()) field("Diagnostic", result.detail);
            cyui::endProperties();
        }
        table("##differences", std::array{"Field", "Recorded", "Recalculated", "Tolerance"}, result.differences,
            [](const auto& row, int) {
                cell(row.field); cell(row.recorded_value); cell(row.recalculated_value);
                cell(row.tolerance ? number(row.tolerance) : detail::tr("Exact"));
            });
        ImGui::TreePop();
    }
}

} // namespace cy::audio::ui
