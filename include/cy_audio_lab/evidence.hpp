#pragma once

#include <cy_audio_lab/models.hpp>
#include <cy_audio_lab/plugin.hpp>

#include <array>
#include <variant>

namespace cy::audio {

struct SourceFile {
    std::filesystem::path path;
    std::string sha256;
    std::uint64_t byte_size{};
    MediaInfo media;
};

struct Annotation {
    std::string id;
    std::string source_sha256;
    int stream_index{};
    FrameRange frames; // begin == end describes a point.
    std::optional<FrequencyBand> band;
    ChannelSelection channel;
    std::string label;
    std::string note;
    std::optional<FourierOptions> fourier;
};

struct AnalysisLogEntry {
    std::string timestamp_utc;
    std::string source_sha256;
    std::string operation;
    Tags parameters;
};

struct AnalysisSlice {
    std::string source_sha256;
    int stream_index{};
    FrameRange frames;
    ChannelSelection channel;
    [[nodiscard]] bool operator==(const AnalysisSlice& other) const {
        return source_sha256 == other.source_sha256 && stream_index == other.stream_index
            && frames.begin == other.frames.begin && frames.end == other.frames.end && channel.mode == other.channel.mode
            && channel.channel == other.channel.channel && channel.other_channel == other.channel.other_channel;
    }
};

struct AnalyzerVersion {
    std::string id;
    std::uint32_t revision{};
    std::string library_version;
    std::string decoder_version;
};

struct ExcerptDerivation {
    AnalyzerVersion analyzer;
    int source_channels{}; // Decoded channel count before selection or mixing.
};

struct CaseExcerpt {
    std::string id;
    AnalysisSlice slice;
    std::filesystem::path relative_path;
    std::string sha256;
    std::uint64_t byte_size{};
    int sample_rate{};
    std::optional<ExcerptDerivation> derivation; // Populated on export. Older manifests may omit it.
};

struct StatsSettings {
    double full_scale_threshold{0.999};
};

struct SpectrogramSettings {
    FourierOptions fourier;
};

struct WaveformSettings {
    std::size_t max_points{1200};
};

struct SpectralPeaksSettings {
    FourierOptions fourier;
    std::optional<FrequencyBand> band; // Defaults to [0, Nyquist].
    std::size_t max_peaks{5};
};

struct SpectralPeaksReport {
    FrequencyBand band;
    double bin_width_hz{};
    SpectralScale scale{};
    std::vector<SpectralPeak> peaks; // Strongest first, with linear values in the selected scale.
};

using ReplaySettings = std::variant<StatsSettings, FourierOptions, ScanOptions, SpectrogramSettings, WaveformSettings,
    SpectralPeaksSettings>;
using ReplayMeasurements = std::variant<SignalStats, Spectrum, std::vector<Finding>, Spectrogram, std::vector<WaveformPoint>,
    SpectralPeaksReport>;

struct RecordedAnalysis {
    std::string id;
    AnalysisSlice slice;
    std::optional<std::string> excerpt_id;
    AnalyzerVersion analyzer;
    ReplaySettings settings;
    ReplayMeasurements measurements;
};

struct RecordedFilteredExcerpt {
    std::string id;
    AnalysisSlice slice;
    std::optional<std::string> excerpt_id; // Unfiltered input excerpt eligible for replay.
    AnalyzerVersion analyzer;
    FrequencyBand band;
    std::filesystem::path relative_path;
    std::string sha256; // Entire mono float32 WAV file, including its header.
    int sample_rate{};
};

struct RecordedChannelStats {
    std::string id;
    std::string source_sha256;
    int stream_index{};
    FrameRange frames;
    AnalyzerVersion analyzer;
    StatsSettings settings;
    std::vector<SignalStats> channels; // In decoded channel order, starting at index 0.
};

enum class ProvenanceStatus { unavailable, missing, invalid, valid_untrusted, valid_trusted };
enum class ProvenanceOrigin { embedded, sidecar };

struct C2paSigner {
    std::optional<std::string> common_name;
    std::optional<std::string> issuer;
    std::optional<std::string> certificate_serial_number;
    std::optional<std::string> algorithm;
    std::optional<std::string> signing_time;

    bool operator==(const C2paSigner&) const = default;
};

struct CaseC2paSidecar {
    std::filesystem::path relative_path;
    std::string sha256;
};

struct RecordedC2paVerification {
    std::string id;
    std::string source_sha256;
    std::optional<CaseC2paSidecar> sidecar;
    std::string trusted_roots_pem;
    std::string sdk_version;
    ProvenanceStatus status{ProvenanceStatus::unavailable};
    std::optional<ProvenanceOrigin> origin;
    std::optional<std::string> active_manifest;
    std::optional<C2paSigner> signer;
};

struct RecordedSpeechDetection {
    std::string id;
    AnalysisSlice slice;
    std::optional<std::string> excerpt_id;
    AnalyzerVersion analyzer;
    std::string onnx_runtime_version;
    std::string model_id;
    std::string model_version;
    std::string model_sha256;
    SpeechDetectionThresholds thresholds;
    ModelResult result;
};

struct RecordedDiscontinuityInspection {
    std::string id;
    std::string source_sha256;
    AnalyzerVersion analyzer;
    DiscontinuityOptions options;
    DiscontinuityReport report;
};

struct CaseComparisonInput {
    std::string source_sha256;
    DecodeOptions decode;
    std::uint64_t frames_decoded{};
};

struct RecordedComparison {
    std::string id;
    CaseComparisonInput reference;
    CaseComparisonInput compared;
    AnalyzerVersion analyzer;
    ComparisonOptions options;
    ComparisonReport report;
};

struct EnfReference {
    double cadence_seconds{1};
    std::vector<std::optional<double>> frequencies_hz;
};

struct CaseEnfOptions {
    EnfOptions trace;
    std::size_t minimum_points{10};
};

struct EnfAnalysisReport {
    int sample_rate{};
    std::uint64_t hop_frames{};
    std::vector<EnfPoint> trace;
    std::optional<EnfMatch> match;
};

struct RecordedEnfAnalysis {
    std::string id;
    AnalysisSlice slice;
    AnalyzerVersion analyzer;
    CaseEnfOptions options;
    EnfReference reference;
    EnfAnalysisReport report;
};

struct DtmfAnalysisReport {
    int sample_rate{};
    std::uint64_t window_frames{};
    std::vector<DtmfEvent> events;
};

struct RecordedDtmfAnalysis {
    std::string id;
    AnalysisSlice slice;
    AnalyzerVersion analyzer;
    DtmfOptions options;
    DtmfAnalysisReport report;
};

enum class ReplayInput { source, excerpt };

struct ReplayResult {
    ReplayMeasurements measurements;
    bool matches_recorded{};
    AnalyzerVersion executed_with;
};

struct ExcerptReplayResult {
    AudioBuffer audio;
    std::string sha256;
    bool matches_recorded{};
    AnalyzerVersion executed_with;
};

struct FilteredExcerptReplayResult {
    AudioBuffer audio;
    std::string sha256;
    bool matches_recorded{};
    AnalyzerVersion executed_with;
};

struct ChannelStatsReplayResult {
    std::vector<SignalStats> channels;
    bool matches_recorded{};
    AnalyzerVersion executed_with;
};

struct CaseSpeechDetectionOptions {
    SpeechDetectionThresholds thresholds;
    std::optional<std::string> excerpt_id;
    bool allow_download{true};
};

struct SpeechDetectionReplayResult {
    ModelAnalysis analysis;
    bool matches_recorded{};
    AnalyzerVersion executed_with;
    std::string onnx_runtime_version;
};

struct DiscontinuityReplayResult {
    DiscontinuityReport report;
    bool matches_recorded{};
    AnalyzerVersion executed_with;
};

struct ComparisonReplayResult {
    ComparisonReport report;
    bool matches_recorded{};
    AnalyzerVersion executed_with;
};

struct EnfReplayResult {
    EnfAnalysisReport report;
    bool matches_recorded{};
    AnalyzerVersion executed_with;
};

struct DtmfReplayResult {
    DtmfAnalysisReport report;
    bool matches_recorded{};
    AnalyzerVersion executed_with;
};

struct RiffChunk {
    std::string id;
    std::uint64_t data_offset{};
    std::uint64_t size{};

    bool operator==(const RiffChunk&) const = default;
};

enum class WaveContainer { riff, rf64, bw64 };

struct WaveStructure {
    std::uint64_t declared_file_size{};
    std::uint64_t trailing_bytes{};
    std::vector<RiffChunk> chunks;
    WaveContainer container{WaveContainer::riff};

    bool operator==(const WaveStructure&) const = default;
};

struct BwfLoudness {
    std::optional<double> integrated_lufs;
    std::optional<double> range_lu;
    std::optional<double> max_true_peak_dbtp;
    std::optional<double> max_momentary_lufs;
    std::optional<double> max_short_term_lufs;

    bool operator==(const BwfLoudness&) const = default;
};

struct BwfMetadata {
    RiffChunk chunk;
    std::uint16_t version{};
    std::string description;
    std::string originator;
    std::string originator_reference;
    std::string origination_date;
    std::string origination_time;
    std::uint64_t time_reference_samples{};
    std::optional<std::array<std::uint8_t, 64>> umid;
    std::optional<BwfLoudness> loudness;
    std::string coding_history;
    bool reserved_bytes_nonzero{};

    bool operator==(const BwfMetadata&) const = default;
};

struct LsbChannelStats {
    std::uint64_t zero_bits{};
    std::uint64_t one_bits{};
    std::uint64_t transitions{};
    double chi_square_balance{};
};

struct CaseDocument;

struct WaveLsbReport {
    unsigned int bits_per_sample{};
    FrameRange frames;
    std::vector<LsbChannelStats> channels;
};

struct RecordedLsbInspection {
    std::string id;
    std::string source_sha256;
    AnalyzerVersion analyzer;
    WaveLsbReport report;
};

struct LsbInspectionReplayResult {
    WaveLsbReport report;
    bool matches_recorded{};
    AnalyzerVersion executed_with;
};

[[nodiscard]] CYAUDIOLAB_API std::string sha256(const std::filesystem::path& path);
[[nodiscard]] CYAUDIOLAB_API SourceFile register_source(const std::filesystem::path& path);
[[nodiscard]] CYAUDIOLAB_API bool verify_source(const SourceFile& source);
[[nodiscard]] CYAUDIOLAB_API std::string serialize_case(const CaseDocument& document);
[[nodiscard]] CYAUDIOLAB_API CaseDocument parse_case(std::string_view json);
[[nodiscard]] CYAUDIOLAB_API std::string render_html_report(const CaseDocument& document);
CYAUDIOLAB_API void save_case(const std::filesystem::path& manifest, const CaseDocument& document);
[[nodiscard]] CYAUDIOLAB_API CaseDocument load_case(const std::filesystem::path& manifest);
[[nodiscard]] CYAUDIOLAB_API CaseExcerpt export_case_excerpt(const CaseDocument& document,
    const std::filesystem::path& directory, const AnalysisSlice& slice, std::string id,
    const std::filesystem::path& relative_path);
[[nodiscard]] CYAUDIOLAB_API bool verify_case_excerpt(const std::filesystem::path& directory, const CaseExcerpt& excerpt);
// Regenerates the mono WAV digest from the verified original without writing a file.
[[nodiscard]] CYAUDIOLAB_API ExcerptReplayResult replay_case_excerpt(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view id);
[[nodiscard]] CYAUDIOLAB_API RecordedAnalysis record_case_analysis(const CaseDocument& document,
    const std::filesystem::path& directory, const AnalysisSlice& slice, std::string id,
    const ReplaySettings& settings, std::optional<std::string> excerpt_id = {});
[[nodiscard]] CYAUDIOLAB_API ReplayResult replay_case_analysis(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view id, ReplayInput input = ReplayInput::source);
[[nodiscard]] CYAUDIOLAB_API RecordedFilteredExcerpt record_case_filtered_excerpt(const CaseDocument& document,
    const std::filesystem::path& directory, const AnalysisSlice& slice, std::string id, FrequencyBand band,
    const std::filesystem::path& relative_path, std::optional<std::string> excerpt_id = {});
[[nodiscard]] CYAUDIOLAB_API bool verify_case_filtered_excerpt(const std::filesystem::path& directory,
    const RecordedFilteredExcerpt& excerpt);
// Recomputes the audio and its WAV digest without writing to the case directory.
[[nodiscard]] CYAUDIOLAB_API FilteredExcerptReplayResult replay_case_filtered_excerpt(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view id, ReplayInput input = ReplayInput::source);
[[nodiscard]] CYAUDIOLAB_API RecordedChannelStats record_case_channel_stats(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view source_sha256, int stream_index, FrameRange frames,
    std::string id, const StatsSettings& settings = {});
// Uses the verified original stream to preserve all decoded channels.
[[nodiscard]] CYAUDIOLAB_API ChannelStatsReplayResult replay_case_channel_stats(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view id);
[[nodiscard]] CYAUDIOLAB_API RecordedSpeechDetection record_case_speech_detection(const CaseDocument& document,
    const std::filesystem::path& directory, const ModelStore& store, const AnalysisSlice& slice, std::string id,
    const CaseSpeechDetectionOptions& options = {}, const DownloadProgress& progress = {}, std::stop_token stop = {});
// Replay uses the saved thresholds and the verified model from the supplied cache.
[[nodiscard]] CYAUDIOLAB_API SpeechDetectionReplayResult replay_case_speech_detection(const CaseDocument& document,
    const std::filesystem::path& directory, const ModelStore& store, std::string_view id,
    ReplayInput input = ReplayInput::source, std::stop_token stop = {});
[[nodiscard]] CYAUDIOLAB_API RecordedDiscontinuityInspection record_case_discontinuities(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view source_sha256, std::string id,
    const DiscontinuityOptions& options = {});
// Replay reads the original container to retain media timestamps and the original channel layout.
[[nodiscard]] CYAUDIOLAB_API DiscontinuityReplayResult replay_case_discontinuities(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view id);
[[nodiscard]] CYAUDIOLAB_API RecordedComparison record_case_comparison(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view reference_sha256, std::string_view compared_sha256,
    std::string id, const ComparisonOptions& options = {}, const DecodeOptions& reference_decode = {},
    const DecodeOptions& compared_decode = {});
[[nodiscard]] CYAUDIOLAB_API ComparisonReplayResult replay_case_comparison(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view id);
// Reference points must have the same cadence as the effective trace hop.
[[nodiscard]] CYAUDIOLAB_API RecordedEnfAnalysis record_case_enf(const CaseDocument& document,
    const std::filesystem::path& directory, const AnalysisSlice& slice, std::string id,
    const EnfReference& reference, const CaseEnfOptions& options = {});
[[nodiscard]] CYAUDIOLAB_API EnfReplayResult replay_case_enf(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view id);
[[nodiscard]] CYAUDIOLAB_API RecordedDtmfAnalysis record_case_dtmf(const CaseDocument& document,
    const std::filesystem::path& directory, const AnalysisSlice& slice, std::string id, const DtmfOptions& options = {});
[[nodiscard]] CYAUDIOLAB_API DtmfReplayResult replay_case_dtmf(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view id);
[[nodiscard]] CYAUDIOLAB_API WaveStructure inspect_wave(const std::filesystem::path& file);
[[nodiscard]] CYAUDIOLAB_API std::vector<BwfMetadata> inspect_bwf(const std::filesystem::path& file);
[[nodiscard]] CYAUDIOLAB_API WaveLsbReport inspect_wave_lsb(const std::filesystem::path& file,
    std::optional<FrameRange> frames = {});
[[nodiscard]] CYAUDIOLAB_API RecordedLsbInspection record_case_lsb_inspection(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view source_sha256, std::string id,
    std::optional<FrameRange> frames = {});
// Replay reads the original integer PCM samples in the recorded frame range.
[[nodiscard]] CYAUDIOLAB_API LsbInspectionReplayResult replay_case_lsb_inspection(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view id);

enum class Mp3MpegVersion { mpeg1, mpeg2, mpeg25 };

struct Mp3StreamProfile {
    Mp3MpegVersion version{};
    int sample_rate{};
    int channels{};
    std::uint64_t audio_frames{};
    std::uint64_t first_audio_offset{};
    std::uint64_t audio_end_offset{};
    std::uint64_t id3v2_bytes{};
    bool has_id3v1{};
    std::uint64_t unparsed_prefix_bytes{};
    std::uint64_t unparsed_suffix_bytes{};
    std::string seek_header;
    std::map<int, std::uint64_t> bitrate_histogram_kbps;
    std::string mpeg_audio_sha256;

    bool operator==(const Mp3StreamProfile&) const = default;
};

enum class Mp3BandwidthFinding { inconclusive, no_early_cutoff, early_cutoff };

struct Mp3EncodingInspection {
    Mp3StreamProfile stream;
    Mp3BandwidthFinding bandwidth_finding{Mp3BandwidthFinding::inconclusive};
    std::optional<double> cutoff_hz;
    std::optional<double> cutoff_drop_db;
    std::uint64_t spectral_frames{};
    std::optional<std::string> spectral_error;
};

enum class Mp3EncodingRelationship { inconclusive, identical_mpeg_audio, matching_content_different_encoding };

struct Mp3EncodingComparison {
    Mp3StreamProfile reference;
    Mp3StreamProfile examined;
    Mp3EncodingRelationship relationship{Mp3EncodingRelationship::inconclusive};
    double reference_coverage{};
    double examined_coverage{};
};

struct WaveContainerInspection {
    WaveStructure structure;
    std::vector<BwfMetadata> bext;

    bool operator==(const WaveContainerInspection&) const = default;
};

using EncodingInspectionReport = std::variant<WaveContainerInspection, Mp3EncodingInspection, Mp3EncodingComparison>;

struct RecordedEncodingInspection {
    std::string id;
    std::string source_sha256;
    std::optional<std::string> reference_sha256;
    AnalyzerVersion analyzer;
    EncodingInspectionReport report;
};

// Result of an analysis plugin, saved from schema 17. Replay requires the same plugin and version.
struct RecordedPluginAnalysis {
    std::string id;
    std::string plugin_id;
    std::string plugin_label;                 // English label of the plugin when the analysis ran.
    std::string plugin_version;
    std::optional<std::string> plugin_sha256; // Library digest of an external plugin.
    AnalysisSlice slice;                      // Empty frame range for file-scope plugins.
    std::optional<FrequencyBand> band;
    std::vector<TimeFrequencyRegion> regions;
    std::optional<PluginReference> reference;
    PluginParameters parameters;              // Complete parameter set used.
    AnalyzerVersion analyzer;
    PluginResult result;
};

// One processing plugin of an exported chain.
struct ProcessingStep {
    std::string plugin_id;
    std::string plugin_label;
    std::string plugin_version;
    std::optional<std::string> plugin_sha256;
    PluginParameters parameters;
    std::optional<FrequencyBand> band;
    std::vector<TimeFrequencyRegion> regions;
    std::optional<PluginReference> reference;
};

// Mono IEEE float WAV produced by a processing chain (isolation, restoration), saved from schema 17.
struct RecordedProcessedExcerpt {
    std::string id;
    AnalysisSlice slice;
    std::vector<ProcessingStep> chain;
    AnalyzerVersion analyzer;
    std::filesystem::path relative_path;
    std::string sha256;
    std::uint64_t byte_size{};
    int sample_rate{};
    std::uint64_t frames{};
};

// Administrative context of an examination, written by the examiner. Free text, saved from schema 16.
struct CaseInformation {
    std::string reference;    // Case or file number.
    std::string examiner;
    std::string organization;
    std::string requester;
    std::string received;     // When the evidence was received, as stated by the examiner.
    std::string acquisition;  // How and from whom the evidence was obtained.
    std::string conclusions;

    [[nodiscard]] bool empty() const noexcept {
        return reference.empty() && examiner.empty() && organization.empty() && requester.empty() && received.empty()
            && acquisition.empty() && conclusions.empty();
    }
    bool operator==(const CaseInformation&) const = default;
};

// What the HTML report shows. Omitted results stay in the case and in its replay; the report states how many.
struct ReportSettings {
    std::vector<std::string> excluded_results; // Identifiers of recorded results.
    bool include_annotations{true};
    bool include_history{true};

    [[nodiscard]] bool is_default() const noexcept {
        return excluded_results.empty() && include_annotations && include_history;
    }
    bool operator==(const ReportSettings&) const = default;
};

struct CaseDocument {
    std::string title;
    std::vector<SourceFile> sources;
    std::vector<Annotation> annotations;
    std::vector<AnalysisLogEntry> history;
    std::vector<CaseExcerpt> excerpts;
    std::vector<RecordedAnalysis> analyses;
    std::vector<RecordedC2paVerification> c2pa_verifications;
    std::vector<RecordedSpeechDetection> speech_detections;
    std::vector<RecordedDiscontinuityInspection> discontinuity_inspections;
    std::vector<RecordedComparison> comparisons;
    std::vector<RecordedEncodingInspection> encoding_inspections;
    std::vector<RecordedLsbInspection> lsb_inspections;
    std::vector<RecordedEnfAnalysis> enf_analyses;
    std::vector<RecordedDtmfAnalysis> dtmf_analyses;
    std::vector<RecordedFilteredExcerpt> filtered_excerpts;
    std::vector<RecordedChannelStats> channel_stats;
    CaseInformation information;
    ReportSettings report;
    std::vector<RecordedPluginAnalysis> plugin_analyses;
    std::vector<RecordedProcessedExcerpt> processed_excerpts;
};

enum class CaseFileKind { source, excerpt, filtered_excerpt, c2pa_sidecar, processed_excerpt };
enum class CaseFileStatus { verified, missing, mismatch, unreadable };

struct CaseFileVerification {
    CaseFileKind kind{};
    std::string id; // Source SHA-256, excerpt ID or C2PA verification ID.
    std::filesystem::path path; // As recorded in the manifest.
    std::string expected_sha256;
    std::optional<std::string> actual_sha256;
    CaseFileStatus status{CaseFileStatus::unreadable};
    std::string detail;
};

enum class CaseReplayStatus { matched, mismatch, blocked, unavailable, error };

struct ReplayMeasurementDifference {
    std::string field;
    std::string recorded_value;
    std::string recalculated_value;
    std::optional<double> tolerance; // Effective absolute difference limit. Empty for exact comparisons.
};

struct CaseAnalysisReplay {
    std::string id;
    std::string analyzer;
    std::optional<ReplayInput> input;
    CaseReplayStatus status{CaseReplayStatus::blocked};
    std::optional<ErrorCode> error;
    std::string detail;
    std::vector<ReplayMeasurementDifference> differences;
};

struct CaseReplayReport {
    std::vector<CaseFileVerification> files;
    std::vector<CaseAnalysisReplay> analyses;
    bool matches_recorded{}; // All files verified and all analyses matched.
};

[[nodiscard]] CYAUDIOLAB_API std::string serialize_case_replay(const CaseReplayReport& replay);
[[nodiscard]] CYAUDIOLAB_API CaseReplayReport parse_case_replay(std::string_view json);
CYAUDIOLAB_API void save_case_replay(const std::filesystem::path& path, const CaseReplayReport& replay);
[[nodiscard]] CYAUDIOLAB_API CaseReplayReport load_case_replay(const std::filesystem::path& path);

// Adds an already executed replay to the report.
[[nodiscard]] CYAUDIOLAB_API std::string render_html_report(const CaseDocument& document, const CaseReplayReport& replay);

// Prefers verified sources, with a verified linked excerpt as a fallback when supported.
// The model store is optional. Replay uses installed models and performs no downloads.
[[nodiscard]] CYAUDIOLAB_API CaseReplayReport replay_case(const CaseDocument& document,
    const std::filesystem::path& directory, const ModelStore* model_store = nullptr);
[[nodiscard]] CYAUDIOLAB_API CaseReplayReport replay_case(const std::filesystem::path& manifest,
    const ModelStore* model_store = nullptr);
// With a plugin registry, recorded plugin analyses and processed excerpts are replayed too; without one they are
// reported as unavailable.
[[nodiscard]] CYAUDIOLAB_API CaseReplayReport replay_case(const CaseDocument& document,
    const std::filesystem::path& directory, const ModelStore* model_store, const PluginRegistry* plugins);

// Runs an analysis plugin on a verified case source. The slice selects the track, range and channel; it is
// widened to the whole track for whole-track plugins and ignored for file-scope plugins.
[[nodiscard]] CYAUDIOLAB_API RecordedPluginAnalysis record_case_plugin_analysis(const CaseDocument& document,
    const std::filesystem::path& directory, const PluginRegistry& plugins, const AnalysisSlice& slice,
    const PluginRun& run, std::string id);

struct PluginReplayResult {
    PluginResult result;
    bool matches_recorded{};
};

[[nodiscard]] CYAUDIOLAB_API PluginReplayResult replay_case_plugin_analysis(const CaseDocument& document,
    const std::filesystem::path& directory, const PluginRegistry& plugins, std::string_view id);

// Runs a processing chain on a verified case source and writes a new mono float WAV under the case directory.
[[nodiscard]] CYAUDIOLAB_API RecordedProcessedExcerpt record_case_processed_excerpt(const CaseDocument& document,
    const std::filesystem::path& directory, const PluginRegistry& plugins, const AnalysisSlice& slice,
    std::span<const PluginRun> chain, const std::filesystem::path& relative_path, std::string id);

struct ProcessedExcerptReplayResult {
    AudioBuffer audio;
    bool matches_recorded{};
    double max_difference{}; // Largest absolute sample difference against the saved file.
};

[[nodiscard]] CYAUDIOLAB_API ProcessedExcerptReplayResult replay_case_processed_excerpt(const CaseDocument& document,
    const std::filesystem::path& directory, const PluginRegistry& plugins, std::string_view id);

struct EncodingInspectionReplayResult {
    EncodingInspectionReport report;
    bool matches_recorded{};
    AnalyzerVersion executed_with;
};

[[nodiscard]] CYAUDIOLAB_API Mp3EncodingInspection inspect_mp3_encoding(const std::filesystem::path& file);
[[nodiscard]] CYAUDIOLAB_API Mp3EncodingComparison compare_mp3_encodings(const std::filesystem::path& reference,
    const std::filesystem::path& examined);
[[nodiscard]] CYAUDIOLAB_API RecordedEncodingInspection record_case_wave_inspection(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view source_sha256, std::string id);
[[nodiscard]] CYAUDIOLAB_API RecordedEncodingInspection record_case_mp3_inspection(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view source_sha256, std::string id);
[[nodiscard]] CYAUDIOLAB_API RecordedEncodingInspection record_case_mp3_comparison(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view reference_sha256, std::string_view examined_sha256, std::string id);
[[nodiscard]] CYAUDIOLAB_API EncodingInspectionReplayResult replay_case_encoding_inspection(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view id);

struct ProvenanceResult {
    ProvenanceStatus status{ProvenanceStatus::unavailable};
    std::string provider;
    std::string manifest_json;
    std::vector<std::string> diagnostics;
    std::string provider_version;
    std::optional<ProvenanceOrigin> origin;
    std::optional<std::string> active_manifest;
    std::optional<C2paSigner> signer;
    // SHA-256 of the binary sidecar passed to the verifier, when supplied and read.
    std::optional<std::string> sidecar_sha256;
};

struct C2paVerificationOptions {
    // An explicit binary .c2pa manifest store replaces the embedded manifest for this check.
    std::optional<std::filesystem::path> sidecar;
    // PEM-encoded trust anchors from the application. Empty uses the SDK's default policy.
    std::string trusted_roots_pem;
};

struct C2paReplayResult {
    ProvenanceResult verification;
    bool matches_recorded{};
};

using ProvenanceVerifier = std::function<ProvenanceResult(const std::filesystem::path&)>;

[[nodiscard]] CYAUDIOLAB_API bool c2pa_available() noexcept;
// Verifies the manifest against the original file with network access disabled.
[[nodiscard]] CYAUDIOLAB_API ProvenanceResult verify_c2pa(const std::filesystem::path& path,
    const C2paVerificationOptions& options = {});
// Uses the built-in C2PA verifier when no callback is supplied.
[[nodiscard]] CYAUDIOLAB_API ProvenanceResult inspect_provenance(const std::filesystem::path& path,
    const ProvenanceVerifier& verifier = {});
// Import the report produced by a C2PA verifier after it checks the exact source file.
[[nodiscard]] CYAUDIOLAB_API ProvenanceResult import_c2pa_validation_report(std::string_view verifier_json);

// For a case verification, options.sidecar must be relative to the case directory.
[[nodiscard]] CYAUDIOLAB_API RecordedC2paVerification record_case_c2pa(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view source_sha256, std::string id,
    const C2paVerificationOptions& options = {});
[[nodiscard]] CYAUDIOLAB_API C2paReplayResult replay_case_c2pa(const CaseDocument& document,
    const std::filesystem::path& directory, std::string_view id);

} // namespace cy::audio
