#include <cy_audio_lab/evidence.hpp>

#include "case_paths.hpp"
#include "case_validation.hpp"
#include "comparison_options.hpp"
#include "discontinuity_options.hpp"
#include "dtmf_options.hpp"
#include "encoding_reproduction.hpp"
#include "enf_options.hpp"
#include "model_scoring.hpp"
#include "operation_control.hpp"
#include "sha256.hpp"
#include "signal_stats.hpp"

#include <nlohmann/json.hpp>

#include "plugin_json.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <deque>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <memory>
#include <set>
#include <sstream>

namespace cy::audio {
namespace {

using Json = nlohmann::json;

[[nodiscard]] std::ifstream open_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw Error(ErrorCode::io, "Cannot open file for inspection");
    return file;
}

[[nodiscard]] std::uint64_t file_size(const std::filesystem::path& path, ErrorCode code) {
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error) throw Error(code, "Cannot determine file size: " + error.message());
    return size;
}

bool valid_digest(std::string_view value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

std::string utf8_path(const std::filesystem::path& path, bool portable = false) {
    const auto value = portable ? path.generic_u8string() : path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

template<typename T>
Json nullable(const std::optional<T>& value) { return value ? Json(*value) : Json(nullptr); }

template<typename T>
std::optional<T> optional_field(const Json& object, const char* name) {
    const auto entry = object.find(name);
    if (entry == object.end() || entry->is_null()) return {};
    return entry->get<T>();
}

std::uint64_t natural(const Json& number) {
    if (number.is_number_unsigned()) return number.get<std::uint64_t>();
    if (number.is_number_integer() && number.get<std::int64_t>() >= 0) return number.get<std::uint64_t>();
    throw Error(ErrorCode::format, "Expected a nonnegative integer in case document");
}

template<typename T>
T bounded_natural(const Json& number, T maximum = std::numeric_limits<T>::max()) {
    const auto value = natural(number);
    if (value > static_cast<std::uint64_t>(maximum)) throw Error(ErrorCode::format, "Case value exceeds its range");
    return static_cast<T>(value);
}

// Rejects fractional and out-of-range numbers, whose conversion to int would be undefined.
int bounded_int(const Json& number) {
    if (number.is_number_integer()) {
        const auto value = number.is_number_unsigned() ? static_cast<std::int64_t>(std::min<std::uint64_t>(number.get<std::uint64_t>(),
            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))) : number.get<std::int64_t>();
        if (value >= std::numeric_limits<int>::min() && value <= std::numeric_limits<int>::max()) return static_cast<int>(value);
    }
    throw Error(ErrorCode::format, "Expected an integer within range in case document");
}

constexpr std::string_view hex_digits = "0123456789abcdef";

std::string encode_hex(std::span<const std::uint8_t> bytes) {
    std::string text;
    for (const auto byte : bytes) {
        text += hex_digits[byte >> 4];
        text += hex_digits[byte & 15];
    }
    return text;
}

std::string decode_hex(std::string_view text) {
    if (text.size() % 2 || text.find_first_not_of(hex_digits) != std::string_view::npos) {
        throw Error(ErrorCode::format, "Invalid hexadecimal evidence data");
    }
    std::string bytes;
    bytes.reserve(text.size() / 2);
    for (std::size_t i = 0; i < text.size(); i += 2) {
        bytes += static_cast<char>(hex_digits.find(text[i]) * 16 + hex_digits.find(text[i + 1]));
    }
    return bytes;
}

Json encode_evidence_text(std::string_view text) {
    Json value(text);
    if (std::ranges::all_of(text, [](unsigned char c) { return c < 0x80; })) return value;
    try {
        static_cast<void>(value.dump());
        return value;
    } catch (const Json::type_error&) {
        return {{"bytes_hex", encode_hex({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()})}};
    }
}

std::string decode_evidence_text(const Json& value) {
    if (value.is_string()) return value.get<std::string>();
    return decode_hex(value.at("bytes_hex").get_ref<const std::string&>());
}

// FFmpeg copies some container tags (WAV INFO, Vorbis comments) as raw bytes that need not be UTF-8.
bool tags_are_utf8(const Tags& tags) {
    try {
        static_cast<void>(Json(tags).dump());
        return true;
    } catch (const Json::type_error&) {
        return false;
    }
}

Json encode_media_tags(const Tags& tags, bool preserve_bytes) {
    Json object(tags);
    if (!preserve_bytes) return object;
    try {
        static_cast<void>(object.dump());
        return object;
    } catch (const Json::type_error&) {
        Json entries = Json::array();
        for (const auto& [name, value] : tags) {
            entries.push_back({encode_evidence_text(name), encode_evidence_text(value)});
        }
        return entries;
    }
}

Tags decode_media_tags(const Json& value) {
    if (value.is_object()) return value.get<Tags>();
    Tags tags;
    for (const auto& entry : value.get_ref<const Json::array_t&>()) {
        if (!entry.is_array() || entry.size() != 2 ||
            !tags.emplace(decode_evidence_text(entry[0]), decode_evidence_text(entry[1])).second) {
            throw Error(ErrorCode::format, "Invalid or duplicate media tag");
        }
    }
    return tags;
}

Json encode_channel(ChannelSelection channel) {
    return {{"mode", channel.mode}, {"index", channel.channel}, {"other", channel.other_channel}};
}

ChannelSelection decode_channel(const Json& channel) {
    return {channel.at("mode").get<ChannelMode>(), bounded_int(channel.at("index")), bounded_int(channel.at("other"))};
}

Json encode_band(const std::optional<FrequencyBand>& band) {
    return band ? Json{{"low_hz", band->low_hz}, {"high_hz", band->high_hz}} : Json(nullptr);
}

std::optional<FrequencyBand> decode_band(const Json& band) {
    if (band.is_null()) return {};
    return FrequencyBand{band.at("low_hz").get<double>(), band.at("high_hz").get<double>()};
}

Json encode_fourier(const FourierOptions& fft) {
    return {{"window_size", fft.window_size}, {"hop_size", fft.hop_size}, {"window", fft.window}, {"scale", fft.scale}};
}

FourierOptions decode_fourier(const Json& fft) {
    const auto size = bounded_natural<std::size_t>(fft.at("window_size"), 1U << 20);
    return {size, bounded_natural<std::size_t>(fft.at("hop_size"), size),
        fft.at("window").get<Window>(), fft.at("scale").get<SpectralScale>()};
}

bool valid_fourier(const FourierOptions& fft) {
    return std::has_single_bit(fft.window_size) && fft.window_size >= 8 && fft.window_size <= (1U << 20)
        && fft.hop_size && fft.hop_size <= fft.window_size && fft.window >= Window::rectangular && fft.window <= Window::blackman
        && fft.scale >= SpectralScale::amplitude && fft.scale <= SpectralScale::power_density;
}

bool valid_channel(ChannelSelection channel, int channels) {
    const auto valid = [&](int index) { return index >= 0 && (!channels || index < channels); };
    return channel.mode == ChannelMode::average || (channel.mode == ChannelMode::single && valid(channel.channel))
        || (channel.mode == ChannelMode::difference && valid(channel.channel) && valid(channel.other_channel));
}

Json encode_track(const AudioTrack& track, bool preserve_tag_bytes = false) {
    return {{"stream_index", track.stream_index}, {"codec", track.codec}, {"sample_rate", track.sample_rate},
        {"channels", track.channels}, {"channel_layout", track.channel_layout},
        {"bits_per_sample", nullable(track.bits_per_sample)}, {"bit_rate", nullable(track.bit_rate)},
        {"start_seconds", nullable(track.start_seconds)}, {"duration_seconds", nullable(track.duration_seconds)},
        {"tags", encode_media_tags(track.tags, preserve_tag_bytes)}};
}

AudioTrack decode_track(const Json& track) {
    return {bounded_int(track.at("stream_index")), track.at("codec").get<std::string>(),
        bounded_int(track.at("sample_rate")), bounded_int(track.at("channels")),
        track.at("channel_layout").get<std::string>(), optional_field<int>(track, "bits_per_sample"),
        optional_field<std::int64_t>(track, "bit_rate"), optional_field<double>(track, "start_seconds"),
        optional_field<double>(track, "duration_seconds"), decode_media_tags(track.at("tags"))};
}

Json encode_source(const SourceFile& source, bool portable, bool preserve_tag_bytes) {
    Json tracks = Json::array();
    for (const auto& track : source.media.audio_tracks) tracks.push_back(encode_track(track, preserve_tag_bytes));
    return {{"path", utf8_path(source.path, portable)}, {"sha256", source.sha256}, {"byte_size", source.byte_size},
        {"container", source.media.container}, {"duration_seconds", nullable(source.media.duration_seconds)},
        {"bit_rate", nullable(source.media.bit_rate)}, {"tags", encode_media_tags(source.media.tags, preserve_tag_bytes)},
        {"audio_tracks", std::move(tracks)}};
}

SourceFile decode_source(const Json& source) {
    const auto path = source.at("path").get<std::string>();
    SourceFile result{std::filesystem::path(std::u8string(path.begin(), path.end())), source.at("sha256").get<std::string>(),
        natural(source.at("byte_size")), {source.at("container").get<std::string>(),
            optional_field<double>(source, "duration_seconds"), optional_field<std::int64_t>(source, "bit_rate"),
            decode_media_tags(source.at("tags")), {}}};
    for (const auto& track : source.at("audio_tracks").get_ref<const Json::array_t&>()) {
        result.media.audio_tracks.push_back(decode_track(track));
    }
    return result;
}

Json encode_annotation(const Annotation& item) {
    return {{"id", item.id}, {"source_sha256", item.source_sha256}, {"stream_index", item.stream_index},
        {"begin_frame", item.frames.begin}, {"end_frame", item.frames.end}, {"band", encode_band(item.band)},
        {"channel", encode_channel(item.channel)}, {"label", item.label}, {"note", item.note},
        {"fourier", item.fourier ? encode_fourier(*item.fourier) : Json(nullptr)}};
}

Annotation decode_annotation(const Json& item) {
    Annotation result;
    result.id = item.at("id").get<std::string>();
    result.source_sha256 = item.at("source_sha256").get<std::string>();
    result.stream_index = item.at("stream_index").get<int>();
    result.frames = {natural(item.at("begin_frame")), natural(item.at("end_frame"))};
    result.band = decode_band(item.at("band"));
    result.channel = decode_channel(item.at("channel"));
    result.label = item.at("label").get<std::string>();
    result.note = item.at("note").get<std::string>();
    const auto& fft = item.at("fourier");
    if (!fft.is_null()) result.fourier = decode_fourier(fft);
    return result;
}

Json encode_slice(const AnalysisSlice& slice) {
    return {{"source_sha256", slice.source_sha256}, {"stream_index", slice.stream_index},
        {"begin_frame", slice.frames.begin}, {"end_frame", slice.frames.end}, {"channel", encode_channel(slice.channel)}};
}

AnalysisSlice decode_slice(const Json& slice) {
    return {slice.at("source_sha256").get<std::string>(), bounded_natural<int>(slice.at("stream_index")),
        {natural(slice.at("begin_frame")), natural(slice.at("end_frame"))}, decode_channel(slice.at("channel"))};
}

Json encode_analyzer(const AnalyzerVersion& version) {
    return {{"id", version.id}, {"revision", version.revision}, {"library_version", version.library_version},
        {"decoder_version", version.decoder_version}};
}

AnalyzerVersion decode_analyzer(const Json& info) {
    return {info.at("id").get<std::string>(), bounded_natural<std::uint32_t>(info.at("revision")),
        info.at("library_version").get<std::string>(), info.at("decoder_version").get<std::string>()};
}

Json encode_excerpt(const CaseExcerpt& excerpt) {
    Json result{{"id", excerpt.id}, {"slice", encode_slice(excerpt.slice)}, {"path", utf8_path(excerpt.relative_path, true)},
        {"sha256", excerpt.sha256}, {"byte_size", excerpt.byte_size}, {"sample_rate", excerpt.sample_rate}};
    if (excerpt.derivation) {
        result["derivation"] = {{"analyzer", encode_analyzer(excerpt.derivation->analyzer)},
            {"source_channels", excerpt.derivation->source_channels}};
    }
    return result;
}

CaseExcerpt decode_excerpt(const Json& excerpt) {
    const auto path = excerpt.at("path").get<std::string>();
    CaseExcerpt result{excerpt.at("id").get<std::string>(), decode_slice(excerpt.at("slice")),
        std::filesystem::path(std::u8string(path.begin(), path.end())), excerpt.at("sha256").get<std::string>(),
        natural(excerpt.at("byte_size")), bounded_natural<int>(excerpt.at("sample_rate")), {}};
    if (const auto derivation = excerpt.find("derivation"); derivation != excerpt.end()) {
        result.derivation = ExcerptDerivation{decode_analyzer(derivation->at("analyzer")),
            bounded_natural<int>(derivation->at("source_channels"))};
    }
    return result;
}

constexpr std::array scan_doubles{
    std::pair{"silence_dbfs", &ScanOptions::silence_dbfs},
    std::pair{"minimum_silence_seconds", &ScanOptions::minimum_silence_seconds},
    std::pair{"full_scale_threshold", &ScanOptions::full_scale_threshold},
    std::pair{"level_jump_db", &ScanOptions::level_jump_db},
    std::pair{"spectral_change_db", &ScanOptions::spectral_change_db},
    std::pair{"tone_prominence_db", &ScanOptions::tone_prominence_db},
    std::pair{"minimum_tone_seconds", &ScanOptions::minimum_tone_seconds},
    std::pair{"scan_window_seconds", &ScanOptions::scan_window_seconds},
    std::pair{"minimum_tone_hz", &ScanOptions::minimum_tone_hz},
};

Json encode_settings(const ReplaySettings& settings) {
    if (const auto* stats = std::get_if<StatsSettings>(&settings)) return {{"full_scale_threshold", stats->full_scale_threshold}};
    if (const auto* fft = std::get_if<FourierOptions>(&settings)) return encode_fourier(*fft);
    if (const auto* stft = std::get_if<SpectrogramSettings>(&settings)) return encode_fourier(stft->fourier);
    if (const auto* waveform = std::get_if<WaveformSettings>(&settings)) return {{"max_points", waveform->max_points}};
    if (const auto* peaks = std::get_if<SpectralPeaksSettings>(&settings)) {
        return {{"fourier", encode_fourier(peaks->fourier)}, {"band", encode_band(peaks->band)}, {"max_peaks", peaks->max_peaks}};
    }
    const auto& config = std::get<ScanOptions>(settings);
    Json result{{"minimum_full_scale_frames", config.minimum_full_scale_frames}};
    for (const auto& [name, field] : scan_doubles) result[name] = config.*field;
    return result;
}

ReplaySettings decode_settings(std::string_view analyzer, const Json& settings) {
    if (analyzer == "signal_stats") return StatsSettings{settings.at("full_scale_threshold").get<double>()};
    if (analyzer == "spectrum") return decode_fourier(settings);
    if (analyzer == "spectrogram") return SpectrogramSettings{decode_fourier(settings)};
    if (analyzer == "waveform") return WaveformSettings{bounded_natural<std::size_t>(settings.at("max_points"))};
    if (analyzer == "spectral_peaks") {
        return SpectralPeaksSettings{decode_fourier(settings.at("fourier")), decode_band(settings.at("band")),
            bounded_natural<std::size_t>(settings.at("max_peaks"))};
    }
    if (analyzer != "scan") throw Error(ErrorCode::unsupported, "Unknown case analyzer");
    ScanOptions result;
    result.minimum_full_scale_frames = bounded_natural<std::size_t>(settings.at("minimum_full_scale_frames"));
    for (const auto& [name, field] : scan_doubles) result.*field = settings.at(name).get<double>();
    return result;
}

Json encode_signal_stats(const SignalStats& stats) {
    return {{"frames", stats.frames}, {"peak", stats.peak}, {"rms", stats.rms},
        {"dc_offset", stats.dc_offset}, {"full_scale_samples", stats.full_scale_samples}};
}

SignalStats decode_signal_stats(const Json& value) {
    return {natural(value.at("frames")), value.at("peak").get<double>(), value.at("rms").get<double>(),
        value.at("dc_offset").get<double>(), natural(value.at("full_scale_samples"))};
}

Json encode_measurements(const ReplayMeasurements& measurements) {
    if (const auto* stats = std::get_if<SignalStats>(&measurements)) return encode_signal_stats(*stats);
    if (const auto* result = std::get_if<Spectrum>(&measurements)) {
        return {{"bin_width_hz", result->bin_width_hz}, {"scale", result->scale}, {"bins", result->bins}};
    }
    if (const auto* result = std::get_if<Spectrogram>(&measurements)) {
        return {{"bin_width_hz", result->bin_width_hz}, {"bins_per_frame", result->bins_per_frame},
            {"window_start_frames", result->window_start_frames}, {"bins", result->bins}};
    }
    if (const auto* result = std::get_if<std::vector<WaveformPoint>>(&measurements)) {
        Json points = Json::array();
        for (const auto& point : *result) {
            points.push_back({{"begin_frame", point.frames.begin}, {"end_frame", point.frames.end},
                {"min", point.min}, {"max", point.max}, {"rms", point.rms}});
        }
        return points;
    }
    if (const auto* result = std::get_if<SpectralPeaksReport>(&measurements)) {
        Json peaks = Json::array();
        for (const auto& peak : result->peaks) peaks.push_back({{"frequency_hz", peak.frequency_hz}, {"value", peak.value}});
        return {{"band", encode_band(result->band)}, {"bin_width_hz", result->bin_width_hz},
            {"scale", result->scale}, {"peaks", std::move(peaks)}};
    }
    Json findings = Json::array();
    for (const auto& item : std::get<std::vector<Finding>>(measurements)) {
        findings.push_back({{"kind", item.kind}, {"begin_frame", item.frames.begin}, {"end_frame", item.frames.end},
            {"band", encode_band(item.band)}, {"measurement", item.measurement}});
    }
    return findings;
}

ReplayMeasurements decode_measurements(const ReplaySettings& settings, const Json& value) {
    if (std::holds_alternative<StatsSettings>(settings)) return decode_signal_stats(value);
    if (std::holds_alternative<FourierOptions>(settings)) {
        return Spectrum{value.at("bin_width_hz").get<double>(), value.at("scale").get<SpectralScale>(),
            value.at("bins").get<std::vector<double>>()};
    }
    if (const auto* config = std::get_if<SpectrogramSettings>(&settings)) {
        Spectrogram result{value.at("bin_width_hz").get<double>(), config->fourier.scale, config->fourier,
            bounded_natural<std::size_t>(value.at("bins_per_frame")), {}, {}};
        for (const auto& start : value.at("window_start_frames").get_ref<const Json::array_t&>()) {
            result.window_start_frames.push_back(natural(start));
        }
        result.bins = value.at("bins").get<std::vector<float>>();
        return result;
    }
    if (std::holds_alternative<WaveformSettings>(settings)) {
        std::vector<WaveformPoint> points;
        const auto& entries = value.get_ref<const Json::array_t&>();
        points.reserve(entries.size());
        for (const auto& point : entries) {
            points.push_back({{natural(point.at("begin_frame")), natural(point.at("end_frame"))},
                point.at("min").get<float>(), point.at("max").get<float>(), point.at("rms").get<double>()});
        }
        return points;
    }
    if (std::holds_alternative<SpectralPeaksSettings>(settings)) {
        const auto band = decode_band(value.at("band"));
        if (!band) throw Error(ErrorCode::format, "Missing spectral peak measurement band");
        SpectralPeaksReport result{*band, value.at("bin_width_hz").get<double>(), value.at("scale").get<SpectralScale>(), {}};
        const auto& entries = value.at("peaks").get_ref<const Json::array_t&>();
        result.peaks.reserve(entries.size());
        for (const auto& peak : entries) result.peaks.push_back({peak.at("frequency_hz").get<double>(), peak.at("value").get<double>()});
        return result;
    }
    std::vector<Finding> result;
    const auto& entries = value.get_ref<const Json::array_t&>();
    result.reserve(entries.size());
    for (const auto& item : entries) {
        result.push_back({item.at("kind").get<FindingKind>(), {natural(item.at("begin_frame")), natural(item.at("end_frame"))},
            decode_band(item.at("band")), item.at("measurement").get<double>()});
    }
    return result;
}

Json encode_filtered_excerpt(const RecordedFilteredExcerpt& record) {
    return {{"id", record.id}, {"slice", encode_slice(record.slice)}, {"excerpt_id", nullable(record.excerpt_id)},
        {"analyzer", encode_analyzer(record.analyzer)}, {"band", encode_band(record.band)},
        {"path", utf8_path(record.relative_path, true)}, {"sha256", record.sha256}, {"sample_rate", record.sample_rate}};
}

RecordedFilteredExcerpt decode_filtered_excerpt(const Json& record) {
    const auto path = record.at("path").get<std::string>();
    const auto band = decode_band(record.at("band"));
    if (!band) throw Error(ErrorCode::format, "Missing filtered excerpt band");
    return {record.at("id").get<std::string>(), decode_slice(record.at("slice")), optional_field<std::string>(record, "excerpt_id"),
        decode_analyzer(record.at("analyzer")), *band, std::filesystem::path(std::u8string(path.begin(), path.end())),
        record.at("sha256").get<std::string>(), bounded_natural<int>(record.at("sample_rate"))};
}

Json encode_channel_stats(const RecordedChannelStats& record) {
    Json channels = Json::array();
    for (const auto& stats : record.channels) channels.push_back(encode_signal_stats(stats));
    return {{"id", record.id}, {"source_sha256", record.source_sha256}, {"stream_index", record.stream_index},
        {"begin_frame", record.frames.begin}, {"end_frame", record.frames.end}, {"analyzer", encode_analyzer(record.analyzer)},
        {"full_scale_threshold", record.settings.full_scale_threshold}, {"channels", std::move(channels)}};
}

RecordedChannelStats decode_channel_stats(const Json& record) {
    RecordedChannelStats result{record.at("id").get<std::string>(), record.at("source_sha256").get<std::string>(),
        bounded_natural<int>(record.at("stream_index")), {natural(record.at("begin_frame")), natural(record.at("end_frame"))},
        decode_analyzer(record.at("analyzer")), {record.at("full_scale_threshold").get<double>()}, {}};
    const auto& channels = record.at("channels").get_ref<const Json::array_t&>();
    result.channels.reserve(channels.size());
    for (const auto& stats : channels) result.channels.push_back(decode_signal_stats(stats));
    return result;
}

Json encode_analysis(const RecordedAnalysis& analysis) {
    return {{"id", analysis.id}, {"slice", encode_slice(analysis.slice)}, {"excerpt_id", nullable(analysis.excerpt_id)},
        {"analyzer", encode_analyzer(analysis.analyzer)},
        {"settings", encode_settings(analysis.settings)}, {"measurements", encode_measurements(analysis.measurements)}};
}

RecordedAnalysis decode_analysis(const Json& analysis, std::uint64_t schema_version) {
    auto version = decode_analyzer(analysis.at("analyzer"));
    if (version.id == "spectrogram" && schema_version < 11) {
        throw Error(ErrorCode::unsupported, "Spectrogram measurements require case schema version 11");
    }
    if (version.id == "waveform" && schema_version < 12) {
        throw Error(ErrorCode::unsupported, "Waveform measurements require case schema version 12");
    }
    if (version.id == "spectral_peaks" && schema_version < 13) {
        throw Error(ErrorCode::unsupported, "Spectral peak measurements require case schema version 13");
    }
    auto settings = decode_settings(version.id, analysis.at("settings"));
    auto measurements = decode_measurements(settings, analysis.at("measurements"));
    return {analysis.at("id").get<std::string>(), decode_slice(analysis.at("slice")),
        optional_field<std::string>(analysis, "excerpt_id"), std::move(version), std::move(settings), std::move(measurements)};
}

constexpr std::array<std::string_view, 3> speech_assessments{"inconclusive", "lower_score", "higher_score"};

std::string_view speech_assessment_name(ModelAssessment assessment) {
    return speech_assessments[static_cast<std::size_t>(assessment)];
}

Json encode_speech_result(const ModelResult& result) {
    Json windows = Json::array();
    for (const auto& segment : result.segments) {
        windows.push_back({{"begin_frame", segment.frames.begin}, {"end_frame", segment.frames.end}, {"score", segment.score}});
    }
    return {{"assessment", speech_assessment_name(result.assessment)}, {"score", nullable(result.score)},
        {"segments", std::move(windows)}, {"diagnostics", result.diagnostics}};
}

Json encode_speech_detection(const RecordedSpeechDetection& record) {
    return {{"id", record.id}, {"slice", encode_slice(record.slice)}, {"excerpt_id", nullable(record.excerpt_id)},
        {"analyzer", encode_analyzer(record.analyzer)}, {"onnx_runtime_version", record.onnx_runtime_version},
        {"model", {{"id", record.model_id}, {"version", record.model_version}, {"sha256", record.model_sha256}}},
        {"thresholds", {{"lower", record.thresholds.lower}, {"higher", record.thresholds.higher}}},
        {"result", encode_speech_result(record.result)}};
}

RecordedSpeechDetection decode_speech_detection(const Json& detection) {
    const auto& model = detection.at("model");
    const auto& thresholds = detection.at("thresholds");
    const auto& value = detection.at("result");
    const auto& assessment = value.at("assessment").get_ref<const std::string&>();
    const auto item = std::ranges::find(speech_assessments, assessment);
    if (item == speech_assessments.end()) throw Error(ErrorCode::format, "Unknown recorded speech assessment");

    ModelResult result{static_cast<ModelAssessment>(item - speech_assessments.begin()), optional_field<double>(value, "score"),
        {}, value.at("diagnostics").get<std::vector<std::string>>()};
    for (const auto& segment : value.at("segments").get_ref<const Json::array_t&>()) {
        result.segments.push_back({{natural(segment.at("begin_frame")), natural(segment.at("end_frame"))},
            segment.at("score").get<double>()});
    }
    return {detection.at("id").get<std::string>(), decode_slice(detection.at("slice")),
        optional_field<std::string>(detection, "excerpt_id"), decode_analyzer(detection.at("analyzer")),
        detection.at("onnx_runtime_version").get<std::string>(), model.at("id").get<std::string>(),
        model.at("version").get<std::string>(), model.at("sha256").get<std::string>(),
        {thresholds.at("lower").get<double>(), thresholds.at("higher").get<double>()}, std::move(result)};
}

constexpr std::array discontinuity_thresholds{
    std::pair{"timestamp_tolerance_seconds", &DiscontinuityOptions::timestamp_tolerance_seconds},
    std::pair{"signal_window_seconds", &DiscontinuityOptions::signal_window_seconds},
    std::pair{"level_change_db", &DiscontinuityOptions::level_change_db},
    std::pair{"high_frequency_change_db", &DiscontinuityOptions::high_frequency_change_db},
    std::pair{"channel_correlation_change", &DiscontinuityOptions::channel_correlation_change},
    std::pair{"sample_jump_ratio", &DiscontinuityOptions::sample_jump_ratio},
    std::pair{"minimum_sample_jump", &DiscontinuityOptions::minimum_sample_jump},
    std::pair{"minimum_signal_dbfs", &DiscontinuityOptions::minimum_signal_dbfs},
};

Json encode_decode_options(const DecodeOptions& options) {
    return {{"stream_index", nullable(options.stream_index)}, {"max_frames", nullable(options.max_frames)}};
}

DecodeOptions decode_recorded_stream_options(const Json& value) {
    DecodeOptions options{bounded_natural<int>(value.at("stream_index")), {}};
    if (!value.at("max_frames").is_null()) options.max_frames = natural(value.at("max_frames"));
    return options;
}

Json encode_discontinuity_options(const DiscontinuityOptions& options) {
    Json value{{"decode", encode_decode_options(options.decode)}};
    for (const auto& [name, field] : discontinuity_thresholds) value[name] = options.*field;
    return value;
}

DiscontinuityOptions decode_discontinuity_options(const Json& value) {
    DiscontinuityOptions options;
    options.decode = decode_recorded_stream_options(value.at("decode"));
    for (const auto& [name, field] : discontinuity_thresholds) options.*field = value.at(name).get<double>();
    return options;
}

constexpr std::array<std::string_view, 4> signal_change_names{
    "level", "high_frequency_balance", "channel_correlation", "sample_jump"};

Json encode_discontinuity_event(const Discontinuity& event) {
    Json timestamp = nullptr;
    if (event.timestamp) {
        const auto& time = *event.timestamp;
        timestamp = {{"expected_seconds", time.expected_seconds}, {"observed_seconds", time.observed_seconds},
            {"delta_seconds", time.delta_seconds}};
    }
    Json signal = nullptr;
    if (event.signal) {
        const auto& data = *event.signal;
        Json changes = Json::array();
        for (const auto& change : data.changes) {
            changes.push_back({{"kind", signal_change_names[static_cast<std::size_t>(change.kind)]},
                {"channel", change.channel}, {"other_channel", nullable(change.other_channel)},
                {"before", change.before}, {"after", change.after}});
        }
        signal = {{"estimated_frame", data.estimated_frame}, {"context_begin_frame", data.context.begin},
            {"context_end_frame", data.context.end}, {"changes", std::move(changes)}};
    }
    return {{"frame", event.frame}, {"timestamp", std::move(timestamp)}, {"signal", std::move(signal)}};
}

Discontinuity decode_discontinuity_event(const Json& value) {
    Discontinuity event{natural(value.at("frame")), {}, {}};
    if (const auto& time = value.at("timestamp"); !time.is_null()) {
        event.timestamp = TimestampDiscontinuity{time.at("expected_seconds").get<double>(),
            time.at("observed_seconds").get<double>(), time.at("delta_seconds").get<double>()};
    }
    if (const auto& data = value.at("signal"); !data.is_null()) {
        SignalDiscontinuity signal{natural(data.at("estimated_frame")),
            {natural(data.at("context_begin_frame")), natural(data.at("context_end_frame"))}, {}};
        for (const auto& change : data.at("changes").get_ref<const Json::array_t&>()) {
            const auto& name = change.at("kind").get_ref<const std::string&>();
            const auto kind = std::ranges::find(signal_change_names, name);
            if (kind == signal_change_names.end()) throw Error(ErrorCode::format, "Unknown discontinuity signal change");
            std::optional<int> other;
            if (!change.at("other_channel").is_null()) other = bounded_natural<int>(change.at("other_channel"));
            signal.changes.push_back({static_cast<SignalChangeKind>(kind - signal_change_names.begin()),
                bounded_natural<int>(change.at("channel")), other, change.at("before").get<double>(),
                change.at("after").get<double>()});
        }
        event.signal = std::move(signal);
    }
    return event;
}

Json encode_discontinuity_report(const DiscontinuityReport& report) {
    Json events = Json::array();
    for (const auto& event : report.events) events.push_back(encode_discontinuity_event(event));
    // Preserving bytes changes nothing for UTF-8 tags and keeps other tags serializable.
    return {{"source", {{"track", encode_track(report.source.track, true)}, {"frames_decoded", report.source.frames_decoded},
                 {"end", report.source.end == DecodeEnd::frame_limit ? "frame_limit" : "end_of_file"}}},
        {"decoded_blocks", report.decoded_blocks}, {"timestamped_blocks", report.timestamped_blocks},
        {"timestamp_comparisons", report.timestamp_comparisons}, {"events", std::move(events)}};
}

DiscontinuityReport decode_discontinuity_report(const Json& value) {
    const auto& source = value.at("source");
    const auto& end = source.at("end").get_ref<const std::string&>();
    if (end != "frame_limit" && end != "end_of_file") throw Error(ErrorCode::format, "Invalid discontinuity decode end");
    DiscontinuityReport report{{decode_track(source.at("track")), natural(source.at("frames_decoded")),
        end == "frame_limit" ? DecodeEnd::frame_limit : DecodeEnd::end_of_file},
        natural(value.at("decoded_blocks")), natural(value.at("timestamped_blocks")),
        natural(value.at("timestamp_comparisons")), {}};
    for (const auto& event : value.at("events").get_ref<const Json::array_t&>()) {
        report.events.push_back(decode_discontinuity_event(event));
    }
    return report;
}

Json encode_discontinuity_inspection(const RecordedDiscontinuityInspection& record) {
    return {{"id", record.id}, {"source_sha256", record.source_sha256}, {"analyzer", encode_analyzer(record.analyzer)},
        {"options", encode_discontinuity_options(record.options)}, {"report", encode_discontinuity_report(record.report)}};
}

RecordedDiscontinuityInspection decode_discontinuity_inspection(const Json& value) {
    return {value.at("id").get<std::string>(), value.at("source_sha256").get<std::string>(), decode_analyzer(value.at("analyzer")),
        decode_discontinuity_options(value.at("options")), decode_discontinuity_report(value.at("report"))};
}

bool valid_discontinuity_report(const DiscontinuityReport& report, const DecodeOptions& options) {
    const auto frames = report.source.frames_decoded;
    const auto& track = report.source.track;
    if (track.stream_index != options.stream_index || track.sample_rate < 0 || track.channels < 0 ||
        (frames && (!track.sample_rate || !track.channels)) || report.decoded_blocks > frames ||
        report.timestamped_blocks > report.decoded_blocks || report.timestamp_comparisons > report.timestamped_blocks) return false;
    if (report.source.end == DecodeEnd::frame_limit) {
        if (options.max_frames != frames) return false;
    } else if (report.source.end != DecodeEnd::end_of_file || (options.max_frames && frames >= *options.max_frames)) {
        return false;
    }
    const auto valid_channel_index = [&](int channel) { return channel >= 0 && channel < track.channels; };
    return std::ranges::is_sorted(report.events, {}, &Discontinuity::frame) &&
        std::ranges::all_of(report.events, [&](const Discontinuity& event) {
            if (event.frame >= frames || (!event.timestamp && !event.signal)) return false;
            if (event.timestamp && (!std::isfinite(event.timestamp->expected_seconds) ||
                !std::isfinite(event.timestamp->observed_seconds) || !std::isfinite(event.timestamp->delta_seconds))) return false;
            if (!event.signal) return true;
            const auto& data = *event.signal;
            return data.context.begin <= data.estimated_frame && data.estimated_frame < data.context.end &&
                data.context.end <= frames && !data.changes.empty() &&
                std::ranges::all_of(data.changes, [&](const SignalChange& change) {
                    return change.kind >= SignalChangeKind::level && change.kind <= SignalChangeKind::sample_jump &&
                        valid_channel_index(change.channel) && std::isfinite(change.before) && std::isfinite(change.after) &&
                        (change.kind == SignalChangeKind::channel_correlation
                            ? change.other_channel && valid_channel_index(*change.other_channel) && *change.other_channel != change.channel
                            : !change.other_channel);
                });
        });
}

Json encode_comparison_input(const CaseComparisonInput& input) {
    return {{"source_sha256", input.source_sha256}, {"decode", encode_decode_options(input.decode)},
        {"frames_decoded", input.frames_decoded}};
}

CaseComparisonInput decode_comparison_input(const Json& value) {
    return {value.at("source_sha256").get<std::string>(), decode_recorded_stream_options(value.at("decode")),
        natural(value.at("frames_decoded"))};
}

Json encode_comparison_options(const ComparisonOptions& options) {
    return {{"reference_channel", encode_channel(options.reference_channel)}, {"compared_channel", encode_channel(options.compared_channel)},
        {"analysis_sample_rate", options.analysis_sample_rate}, {"minimum_correlation", options.minimum_correlation},
        {"minimum_match_seconds", options.minimum_match_seconds}, {"minimum_change_seconds", options.minimum_change_seconds}};
}

ComparisonOptions decode_comparison_options(const Json& value) {
    return {decode_channel(value.at("reference_channel")), decode_channel(value.at("compared_channel")),
        bounded_natural<int>(value.at("analysis_sample_rate")), value.at("minimum_correlation").get<double>(),
        value.at("minimum_match_seconds").get<double>(), value.at("minimum_change_seconds").get<double>()};
}

Json encode_frame_range(FrameRange frames) {
    return {{"begin_frame", frames.begin}, {"end_frame", frames.end}};
}

FrameRange decode_frame_range(const Json& value) {
    return {natural(value.at("begin_frame")), natural(value.at("end_frame"))};
}

constexpr std::array<std::string_view, 3> comparison_change_names{"missing", "added", "repeated"};

Json encode_comparison_report(const ComparisonReport& report) {
    Json aligned = Json::array();
    for (const auto& span : report.aligned) {
        aligned.push_back({{"reference", encode_frame_range(span.reference)}, {"compared", encode_frame_range(span.compared)},
            {"correlation", span.correlation}});
    }
    Json changes = Json::array();
    for (const auto& change : report.changes) {
        changes.push_back({{"kind", comparison_change_names[static_cast<std::size_t>(change.kind)]},
            {"reference", change.reference ? encode_frame_range(*change.reference) : Json(nullptr)},
            {"compared", change.compared ? encode_frame_range(*change.compared) : Json(nullptr)},
            {"correlation", nullable(change.correlation)}});
    }
    return {{"reference_sample_rate", report.reference_sample_rate}, {"compared_sample_rate", report.compared_sample_rate},
        {"initial_offset_seconds", nullable(report.initial_offset_seconds)}, {"aligned", std::move(aligned)}, {"changes", std::move(changes)}};
}

ComparisonReport decode_comparison_report(const Json& value) {
    ComparisonReport report{bounded_natural<int>(value.at("reference_sample_rate")), bounded_natural<int>(value.at("compared_sample_rate")),
        optional_field<double>(value, "initial_offset_seconds"), {}, {}};
    for (const auto& span : value.at("aligned").get_ref<const Json::array_t&>()) {
        report.aligned.push_back({decode_frame_range(span.at("reference")), decode_frame_range(span.at("compared")),
            span.at("correlation").get<double>()});
    }
    for (const auto& change : value.at("changes").get_ref<const Json::array_t&>()) {
        const auto& name = change.at("kind").get_ref<const std::string&>();
        const auto kind = std::ranges::find(comparison_change_names, name);
        if (kind == comparison_change_names.end()) throw Error(ErrorCode::format, "Unknown recording comparison change");
        ComparisonChange item{static_cast<ComparisonChangeKind>(kind - comparison_change_names.begin()), {}, {},
            optional_field<double>(change, "correlation")};
        if (!change.at("reference").is_null()) item.reference = decode_frame_range(change.at("reference"));
        if (!change.at("compared").is_null()) item.compared = decode_frame_range(change.at("compared"));
        report.changes.push_back(item);
    }
    return report;
}

Json encode_comparison(const RecordedComparison& record) {
    return {{"id", record.id}, {"reference", encode_comparison_input(record.reference)}, {"compared", encode_comparison_input(record.compared)},
        {"analyzer", encode_analyzer(record.analyzer)}, {"options", encode_comparison_options(record.options)},
        {"report", encode_comparison_report(record.report)}};
}

RecordedComparison decode_comparison(const Json& value) {
    return {value.at("id").get<std::string>(), decode_comparison_input(value.at("reference")),
        decode_comparison_input(value.at("compared")), decode_analyzer(value.at("analyzer")),
        decode_comparison_options(value.at("options")), decode_comparison_report(value.at("report"))};
}

bool valid_comparison_report(const RecordedComparison& record) {
    const auto& report = record.report;
    if (report.reference_sample_rate <= 0 || report.compared_sample_rate <= 0) return false;
    if (report.aligned.empty()) return !report.initial_offset_seconds && report.changes.empty();
    if (!report.initial_offset_seconds || !std::isfinite(*report.initial_offset_seconds)) return false;

    const auto valid_range = [](FrameRange range, std::uint64_t end) { return range.begin <= range.end && range.end <= end; };
    const auto valid_correlation = [](double value) { return value >= 0 && value <= 1; };
    const auto reference_end = record.reference.frames_decoded;
    const auto compared_end = record.compared.frames_decoded;
    std::uint64_t previous_reference_end = 0;
    std::uint64_t previous_compared_end = 0;
    for (const auto& span : report.aligned) {
        if (span.reference.begin < previous_reference_end || span.compared.begin < previous_compared_end ||
            !valid_range(span.reference, reference_end) || !valid_range(span.compared, compared_end) ||
            !valid_correlation(span.correlation)) return false;
        previous_reference_end = span.reference.end;
        previous_compared_end = span.compared.end;
    }
    return std::ranges::all_of(report.changes, [&](const ComparisonChange& change) {
        const bool reference = change.reference && valid_range(*change.reference, reference_end);
        const bool compared = change.compared && valid_range(*change.compared, compared_end);
        switch (change.kind) {
        case ComparisonChangeKind::missing: return reference && !change.compared && !change.correlation;
        case ComparisonChangeKind::added: return !change.reference && compared && !change.correlation;
        case ComparisonChangeKind::repeated:
            return reference && compared && change.correlation && valid_correlation(*change.correlation);
        }
        return false;
    });
}

constexpr std::array<std::pair<ProvenanceStatus, std::string_view>, 5> provenance_statuses{{
    {ProvenanceStatus::unavailable, "unavailable"},
    {ProvenanceStatus::missing, "missing"},
    {ProvenanceStatus::invalid, "invalid"},
    {ProvenanceStatus::valid_untrusted, "valid_untrusted"},
    {ProvenanceStatus::valid_trusted, "valid_trusted"},
}};

std::string_view provenance_status_name(ProvenanceStatus status) {
    const auto item = std::ranges::find(provenance_statuses, status, &decltype(provenance_statuses)::value_type::first);
    if (item == provenance_statuses.end()) throw Error(ErrorCode::format, "Invalid recorded C2PA status");
    return item->second;
}

C2paSigner decode_signer(const Json& signature) {
    if (!signature.is_object()) throw Error(ErrorCode::format, "Expected a C2PA signer object");
    return {
        optional_field<std::string>(signature, "common_name"),
        optional_field<std::string>(signature, "issuer"),
        optional_field<std::string>(signature, "cert_serial_number"),
        optional_field<std::string>(signature, "alg"),
        optional_field<std::string>(signature, "time"),
    };
}

Json encode_c2pa(const RecordedC2paVerification& record) {
    Json sidecar = nullptr;
    if (record.sidecar) {
        sidecar = {{"relative_path", utf8_path(record.sidecar->relative_path, true)}, {"sha256", record.sidecar->sha256}};
    }
    Json signer = nullptr;
    if (record.signer) {
        const auto& cert = *record.signer;
        signer = {{"common_name", nullable(cert.common_name)}, {"issuer", nullable(cert.issuer)},
            {"cert_serial_number", nullable(cert.certificate_serial_number)}, {"alg", nullable(cert.algorithm)},
            {"time", nullable(cert.signing_time)}};
    }
    Json origin = nullptr;
    if (record.origin) origin = *record.origin == ProvenanceOrigin::embedded ? "embedded" : "sidecar";
    return {{"id", record.id}, {"source_sha256", record.source_sha256}, {"sidecar", std::move(sidecar)},
        {"trusted_roots_pem", record.trusted_roots_pem}, {"sdk_version", record.sdk_version},
        {"status", provenance_status_name(record.status)}, {"origin", std::move(origin)},
        {"active_manifest", nullable(record.active_manifest)}, {"signer", std::move(signer)}};
}

RecordedC2paVerification decode_c2pa(const Json& value) {
    RecordedC2paVerification record;
    record.id = value.at("id").get<std::string>();
    record.source_sha256 = value.at("source_sha256").get<std::string>();
    record.trusted_roots_pem = value.at("trusted_roots_pem").get<std::string>();
    record.sdk_version = value.at("sdk_version").get<std::string>();
    const auto& status = value.at("status").get_ref<const std::string&>();
    const auto item = std::ranges::find(provenance_statuses, status, &decltype(provenance_statuses)::value_type::second);
    if (item == provenance_statuses.end()) throw Error(ErrorCode::format, "Unknown recorded C2PA status");
    record.status = item->first;
    if (const auto origin = optional_field<std::string>(value, "origin")) {
        if (*origin == "embedded") record.origin = ProvenanceOrigin::embedded;
        else if (*origin == "sidecar") record.origin = ProvenanceOrigin::sidecar;
        else throw Error(ErrorCode::format, "Unknown recorded C2PA manifest origin");
    }
    record.active_manifest = optional_field<std::string>(value, "active_manifest");
    if (const auto& signer = value.at("signer"); !signer.is_null()) record.signer = decode_signer(signer);
    if (const auto& sidecar = value.at("sidecar"); !sidecar.is_null()) {
        const auto& path = sidecar.at("relative_path").get_ref<const std::string&>();
        record.sidecar = CaseC2paSidecar{std::filesystem::path(std::u8string(path.begin(), path.end())),
            sidecar.at("sha256").get<std::string>()};
    }
    return record;
}

template<class Enum, std::size_t N>
Enum decode_encoding_enum(const Json& value, const std::array<std::string_view, N>& names) {
    const auto item = std::ranges::find(names, value.get_ref<const std::string&>());
    if (item == names.end()) throw Error(ErrorCode::format, "Unknown encoding inspection value");
    return static_cast<Enum>(item - names.begin());
}

constexpr std::array<std::string_view, 3> wave_container_names{"RIFF", "RF64", "BW64"};
constexpr std::array<std::string_view, 3> mpeg_version_names{"MPEG-1", "MPEG-2", "MPEG-2.5"};
constexpr std::array<std::string_view, 3> mp3_bandwidth_names{"inconclusive", "no_early_cutoff", "early_cutoff"};
constexpr std::array<std::string_view, 3> mp3_relationship_names{
    "inconclusive", "identical_mpeg_audio", "matching_content_different_encoding"};

Json encode_riff_chunk(const RiffChunk& chunk) {
    return {{"id", encode_evidence_text(chunk.id)}, {"data_offset", chunk.data_offset}, {"size", chunk.size}};
}

RiffChunk decode_riff_chunk(const Json& value) {
    return {decode_evidence_text(value.at("id")), natural(value.at("data_offset")), natural(value.at("size"))};
}

constexpr std::array bwf_loudness_fields{
    std::pair{"integrated_lufs", &BwfLoudness::integrated_lufs}, std::pair{"range_lu", &BwfLoudness::range_lu},
    std::pair{"max_true_peak_dbtp", &BwfLoudness::max_true_peak_dbtp},
    std::pair{"max_momentary_lufs", &BwfLoudness::max_momentary_lufs},
    std::pair{"max_short_term_lufs", &BwfLoudness::max_short_term_lufs},
};

Json encode_bext(const BwfMetadata& item) {
    Json loudness = nullptr;
    if (item.loudness) {
        for (const auto& [name, member] : bwf_loudness_fields) loudness[name] = nullable((*item.loudness).*member);
    }
    return {{"chunk", encode_riff_chunk(item.chunk)}, {"version", item.version},
        {"description", encode_evidence_text(item.description)}, {"originator", encode_evidence_text(item.originator)},
        {"originator_reference", encode_evidence_text(item.originator_reference)},
        {"origination_date", encode_evidence_text(item.origination_date)}, {"origination_time", encode_evidence_text(item.origination_time)},
        {"time_reference_samples", item.time_reference_samples}, {"umid", item.umid ? Json(encode_hex(*item.umid)) : Json(nullptr)},
        {"loudness", std::move(loudness)}, {"coding_history", encode_evidence_text(item.coding_history)},
        {"reserved_bytes_nonzero", item.reserved_bytes_nonzero}};
}

BwfMetadata decode_bext(const Json& value) {
    BwfMetadata item;
    item.chunk = decode_riff_chunk(value.at("chunk"));
    item.version = bounded_natural<std::uint16_t>(value.at("version"));
    item.description = decode_evidence_text(value.at("description"));
    item.originator = decode_evidence_text(value.at("originator"));
    item.originator_reference = decode_evidence_text(value.at("originator_reference"));
    item.origination_date = decode_evidence_text(value.at("origination_date"));
    item.origination_time = decode_evidence_text(value.at("origination_time"));
    item.time_reference_samples = natural(value.at("time_reference_samples"));
    if (const auto umid = optional_field<std::string>(value, "umid")) {
        if (umid->size() != 128) throw Error(ErrorCode::format, "Expected a 64-byte BWF UMID");
        const auto bytes = decode_hex(*umid);
        std::ranges::transform(bytes, item.umid.emplace().begin(), [](char byte) { return static_cast<std::uint8_t>(byte); });
    }
    if (const auto& loudness = value.at("loudness"); !loudness.is_null()) {
        auto& fields = item.loudness.emplace();
        for (const auto& [name, member] : bwf_loudness_fields) {
            fields.*member = loudness.at(name).is_null() ? std::nullopt : std::optional(loudness.at(name).get<double>());
        }
    }
    item.coding_history = decode_evidence_text(value.at("coding_history"));
    item.reserved_bytes_nonzero = value.at("reserved_bytes_nonzero").get<bool>();
    return item;
}

Json encode_wave_container(const WaveContainerInspection& report) {
    const auto& structure = report.structure;
    Json chunks = Json::array();
    Json bext = Json::array();
    for (const auto& chunk : structure.chunks) chunks.push_back(encode_riff_chunk(chunk));
    for (const auto& item : report.bext) bext.push_back(encode_bext(item));
    return {{"container", wave_container_names[static_cast<std::size_t>(structure.container)]},
        {"declared_file_size", structure.declared_file_size}, {"trailing_bytes", structure.trailing_bytes},
        {"chunks", std::move(chunks)}, {"bext", std::move(bext)}};
}

WaveContainerInspection decode_wave_container(const Json& value) {
    WaveContainerInspection report;
    report.structure.container = decode_encoding_enum<WaveContainer>(value.at("container"), wave_container_names);
    report.structure.declared_file_size = natural(value.at("declared_file_size"));
    report.structure.trailing_bytes = natural(value.at("trailing_bytes"));
    for (const auto& chunk : value.at("chunks").get_ref<const Json::array_t&>()) {
        report.structure.chunks.push_back(decode_riff_chunk(chunk));
    }
    for (const auto& item : value.at("bext").get_ref<const Json::array_t&>()) report.bext.push_back(decode_bext(item));
    return report;
}

Json encode_mp3_stream(const Mp3StreamProfile& stream) {
    Json histogram = Json::array();
    for (const auto& [rate, frames] : stream.bitrate_histogram_kbps) {
        histogram.push_back({{"kbps", rate}, {"frames", frames}});
    }
    return {{"version", mpeg_version_names[static_cast<std::size_t>(stream.version)]}, {"sample_rate", stream.sample_rate},
        {"channels", stream.channels}, {"audio_frames", stream.audio_frames}, {"first_audio_offset", stream.first_audio_offset},
        {"audio_end_offset", stream.audio_end_offset}, {"id3v2_bytes", stream.id3v2_bytes}, {"has_id3v1", stream.has_id3v1},
        {"unparsed_prefix_bytes", stream.unparsed_prefix_bytes}, {"unparsed_suffix_bytes", stream.unparsed_suffix_bytes},
        {"seek_header", stream.seek_header}, {"bitrate_histogram_kbps", std::move(histogram)},
        {"mpeg_audio_sha256", stream.mpeg_audio_sha256}};
}

Mp3StreamProfile decode_mp3_stream(const Json& value) {
    Mp3StreamProfile stream{decode_encoding_enum<Mp3MpegVersion>(value.at("version"), mpeg_version_names),
        bounded_natural<int>(value.at("sample_rate")), bounded_natural<int>(value.at("channels")),
        natural(value.at("audio_frames")), natural(value.at("first_audio_offset")), natural(value.at("audio_end_offset")),
        natural(value.at("id3v2_bytes")), value.at("has_id3v1").get<bool>(), natural(value.at("unparsed_prefix_bytes")),
        natural(value.at("unparsed_suffix_bytes")), value.at("seek_header").get<std::string>(), {},
        value.at("mpeg_audio_sha256").get<std::string>()};
    for (const auto& item : value.at("bitrate_histogram_kbps").get_ref<const Json::array_t&>()) {
        if (!stream.bitrate_histogram_kbps.emplace(bounded_natural<int>(item.at("kbps")), natural(item.at("frames"))).second) {
            throw Error(ErrorCode::format, "Duplicate recorded MPEG bitrate");
        }
    }
    return stream;
}

Json encode_encoding_report(const EncodingInspectionReport& report) {
    if (const auto* wave = std::get_if<WaveContainerInspection>(&report)) return encode_wave_container(*wave);
    if (const auto* mp3 = std::get_if<Mp3EncodingInspection>(&report)) {
        return {{"stream", encode_mp3_stream(mp3->stream)},
            {"bandwidth_finding", mp3_bandwidth_names[static_cast<std::size_t>(mp3->bandwidth_finding)]},
            {"cutoff_hz", nullable(mp3->cutoff_hz)}, {"cutoff_drop_db", nullable(mp3->cutoff_drop_db)},
            {"spectral_frames", mp3->spectral_frames},
            {"spectral_error", mp3->spectral_error ? encode_evidence_text(*mp3->spectral_error) : Json(nullptr)}};
    }
    const auto& comparison = std::get<Mp3EncodingComparison>(report);
    return {{"reference", encode_mp3_stream(comparison.reference)}, {"examined", encode_mp3_stream(comparison.examined)},
        {"relationship", mp3_relationship_names[static_cast<std::size_t>(comparison.relationship)]},
        {"reference_coverage", comparison.reference_coverage}, {"examined_coverage", comparison.examined_coverage}};
}

EncodingInspectionReport decode_encoding_report(std::string_view id, const Json& value) {
    using detail::EncodingInspector;
    const auto inspector = std::ranges::find(detail::encoding_analyzer_ids, id);
    if (inspector == detail::encoding_analyzer_ids.end()) throw Error(ErrorCode::unsupported, "Unknown encoding inspection analyzer");
    switch (static_cast<EncodingInspector>(inspector - detail::encoding_analyzer_ids.begin())) {
    case EncodingInspector::wave: return decode_wave_container(value);
    case EncodingInspector::mp3: {
        const auto& error = value.at("spectral_error");
        std::optional<std::string> diagnostic;
        if (!error.is_null()) diagnostic = decode_evidence_text(error);
        return Mp3EncodingInspection{decode_mp3_stream(value.at("stream")),
            decode_encoding_enum<Mp3BandwidthFinding>(value.at("bandwidth_finding"), mp3_bandwidth_names),
            optional_field<double>(value, "cutoff_hz"), optional_field<double>(value, "cutoff_drop_db"),
            natural(value.at("spectral_frames")), std::move(diagnostic)};
    }
    case EncodingInspector::mp3_comparison:
        return Mp3EncodingComparison{decode_mp3_stream(value.at("reference")), decode_mp3_stream(value.at("examined")),
            decode_encoding_enum<Mp3EncodingRelationship>(value.at("relationship"), mp3_relationship_names),
            value.at("reference_coverage").get<double>(), value.at("examined_coverage").get<double>()};
    }
    throw Error(ErrorCode::unsupported, "Unknown encoding inspection analyzer");
}

Json encode_encoding_inspection(const RecordedEncodingInspection& record) {
    return {{"id", record.id}, {"source_sha256", record.source_sha256}, {"reference_sha256", nullable(record.reference_sha256)},
        {"analyzer", encode_analyzer(record.analyzer)}, {"report", encode_encoding_report(record.report)}};
}

RecordedEncodingInspection decode_encoding_inspection(const Json& value) {
    auto analyzer = decode_analyzer(value.at("analyzer"));
    auto report = decode_encoding_report(analyzer.id, value.at("report"));
    return {value.at("id").get<std::string>(), value.at("source_sha256").get<std::string>(),
        optional_field<std::string>(value, "reference_sha256"), std::move(analyzer), std::move(report)};
}

Json encode_lsb_inspection(const RecordedLsbInspection& record) {
    Json channels = Json::array();
    for (const auto& channel : record.report.channels) {
        channels.push_back({{"zero_bits", channel.zero_bits}, {"one_bits", channel.one_bits},
            {"transitions", channel.transitions}, {"chi_square_balance", channel.chi_square_balance}});
    }
    return {{"id", record.id}, {"source_sha256", record.source_sha256}, {"analyzer", encode_analyzer(record.analyzer)},
        {"report", {{"bits_per_sample", record.report.bits_per_sample}, {"frames", encode_frame_range(record.report.frames)},
            {"channels", std::move(channels)}}}};
}

RecordedLsbInspection decode_lsb_inspection(const Json& value) {
    const auto& data = value.at("report");
    WaveLsbReport report{bounded_natural<unsigned int>(data.at("bits_per_sample")), decode_frame_range(data.at("frames")), {}};
    for (const auto& channel : data.at("channels").get_ref<const Json::array_t&>()) {
        report.channels.push_back({natural(channel.at("zero_bits")), natural(channel.at("one_bits")),
            natural(channel.at("transitions")), channel.at("chi_square_balance").get<double>()});
    }
    return {value.at("id").get<std::string>(), value.at("source_sha256").get<std::string>(), decode_analyzer(value.at("analyzer")),
        std::move(report)};
}

bool valid_lsb_report(const WaveLsbReport& report, std::uint64_t source_bytes) {
    if (report.bits_per_sample == 0 || report.bits_per_sample > 32 || report.channels.empty() ||
        report.frames.begin > report.frames.end || report.frames.end > source_bytes / report.channels.size()) return false;
    const auto frames = report.frames.end - report.frames.begin;
    const auto maximum_transitions = frames ? frames - 1 : 0;
    return std::ranges::all_of(report.channels, [&](const LsbChannelStats& channel) {
        return channel.zero_bits <= frames && channel.one_bits == frames - channel.zero_bits &&
            channel.transitions <= maximum_transitions && std::isfinite(channel.chi_square_balance) &&
            channel.chi_square_balance >= 0 && (frames != 0 || channel.chi_square_balance == 0);
    });
}

constexpr std::array enf_fields{
    std::pair{"nominal_hz", &EnfOptions::nominal_hz}, std::pair{"search_radius_hz", &EnfOptions::search_radius_hz},
    std::pair{"window_seconds", &EnfOptions::window_seconds}, std::pair{"hop_seconds", &EnfOptions::hop_seconds},
    std::pair{"minimum_prominence_db", &EnfOptions::minimum_prominence_db},
};

Json encode_enf_options(const CaseEnfOptions& options) {
    Json value{{"minimum_points", options.minimum_points}};
    for (const auto& [name, member] : enf_fields) value[name] = options.trace.*member;
    return value;
}

CaseEnfOptions decode_enf_options(const Json& value) {
    CaseEnfOptions options;
    options.minimum_points = bounded_natural<std::size_t>(value.at("minimum_points"));
    for (const auto& [name, member] : enf_fields) options.trace.*member = value.at(name).get<double>();
    return options;
}

Json encode_enf_report(const EnfAnalysisReport& report) {
    Json trace = Json::array();
    for (const auto& point : report.trace) {
        trace.push_back({{"center_frame", point.center_frame}, {"frequency_hz", nullable(point.frequency_hz)},
            {"prominence_db", point.prominence_db}});
    }
    Json match = nullptr;
    if (report.match) {
        match = {{"reference_offset", report.match->reference_offset}, {"matched_points", report.match->matched_points},
            {"correlation", report.match->correlation}};
    }
    return {{"sample_rate", report.sample_rate}, {"hop_frames", report.hop_frames}, {"trace", std::move(trace)}, {"match", std::move(match)}};
}

EnfAnalysisReport decode_enf_report(const Json& value) {
    EnfAnalysisReport report{bounded_natural<int>(value.at("sample_rate")), natural(value.at("hop_frames")), {}, {}};
    for (const auto& point : value.at("trace").get_ref<const Json::array_t&>()) {
        report.trace.push_back({natural(point.at("center_frame")), optional_field<double>(point, "frequency_hz"),
            point.at("prominence_db").get<double>()});
    }
    if (const auto& match = value.at("match"); !match.is_null()) {
        report.match = EnfMatch{bounded_natural<std::size_t>(match.at("reference_offset")),
            bounded_natural<std::size_t>(match.at("matched_points")), match.at("correlation").get<double>()};
    }
    return report;
}

Json encode_enf_analysis(const RecordedEnfAnalysis& record) {
    Json frequencies = Json::array();
    for (const auto hz : record.reference.frequencies_hz) frequencies.push_back(nullable(hz));
    return {{"id", record.id}, {"slice", encode_slice(record.slice)}, {"analyzer", encode_analyzer(record.analyzer)},
        {"options", encode_enf_options(record.options)}, {"reference", {{"cadence_seconds", record.reference.cadence_seconds},
            {"frequencies_hz", std::move(frequencies)}}}, {"report", encode_enf_report(record.report)}};
}

RecordedEnfAnalysis decode_enf_analysis(const Json& value) {
    const auto& reference = value.at("reference");
    EnfReference input{reference.at("cadence_seconds").get<double>(), {}};
    for (const auto& hz : reference.at("frequencies_hz").get_ref<const Json::array_t&>()) {
        input.frequencies_hz.push_back(hz.is_null() ? std::nullopt : std::optional(hz.get<double>()));
    }
    return {value.at("id").get<std::string>(), decode_slice(value.at("slice")), decode_analyzer(value.at("analyzer")),
        decode_enf_options(value.at("options")), std::move(input), decode_enf_report(value.at("report"))};
}

bool valid_enf_analysis(const RecordedEnfAnalysis& record) {
    const auto& report = record.report;
    const auto& reference = record.reference.frequencies_hz;
    const auto grid = detail::enf_grid(record.options.trace, report.sample_rate);
    if (!grid || grid->hop_frames != report.hop_frames || record.options.minimum_points < 3 ||
        !detail::same_enf_cadence(record.reference.cadence_seconds, grid->hop_frames, report.sample_rate) ||
        !std::ranges::all_of(reference, detail::usable_enf_frequency)) return false;
    const auto frames = record.slice.frames.end - record.slice.frames.begin;
    const auto points = frames < grid->window_frames ? 0 : 1 + (frames - grid->window_frames) / report.hop_frames;
    if (report.trace.size() != points) return false;
    for (std::size_t i = 0; i < report.trace.size(); ++i) {
        const auto& point = report.trace[i];
        const auto center = record.slice.frames.begin + grid->window_frames / 2 + i * report.hop_frames;
        if (point.center_frame != center || !detail::usable_enf_frequency(point.frequency_hz) ||
            !std::isfinite(point.prominence_db) || point.prominence_db < 0) return false;
    }
    if (!report.match) return true;
    const auto& match = *report.match;
    if (reference.size() < report.trace.size() || match.reference_offset > reference.size() - report.trace.size() ||
        match.matched_points < record.options.minimum_points || !(match.correlation >= -1 && match.correlation <= 1)) return false;
    std::size_t pairs = 0;
    for (std::size_t i = 0; i < report.trace.size(); ++i) {
        if (report.trace[i].frequency_hz && reference[match.reference_offset + i]) ++pairs;
    }
    return pairs == match.matched_points;
}

constexpr std::array dtmf_fields{
    std::pair{"window_seconds", &DtmfOptions::window_seconds},
    std::pair{"minimum_mean_power", &DtmfOptions::minimum_mean_power},
    std::pair{"minimum_pair_energy_fraction", &DtmfOptions::minimum_pair_energy_fraction},
    std::pair{"minimum_group_power_ratio", &DtmfOptions::minimum_group_power_ratio},
    std::pair{"minimum_peak_dominance_ratio", &DtmfOptions::minimum_peak_dominance_ratio},
};

Json encode_dtmf_options(const DtmfOptions& options) {
    Json value{{"minimum_consecutive_windows", options.minimum_consecutive_windows}};
    for (const auto& [name, member] : dtmf_fields) value[name] = options.*member;
    return value;
}

DtmfOptions decode_dtmf_options(const Json& value) {
    DtmfOptions options;
    options.minimum_consecutive_windows = bounded_natural<std::size_t>(value.at("minimum_consecutive_windows"));
    for (const auto& [name, member] : dtmf_fields) options.*member = value.at(name).get<double>();
    return options;
}

Json encode_dtmf_analysis(const RecordedDtmfAnalysis& record) {
    Json events = Json::array();
    for (const auto& event : record.report.events) {
        events.push_back({{"symbol", std::string(1, event.symbol)}, {"frames", encode_frame_range(event.frames)},
            {"pair_energy_fraction", event.pair_energy_fraction}});
    }
    return {{"id", record.id}, {"slice", encode_slice(record.slice)}, {"analyzer", encode_analyzer(record.analyzer)},
        {"options", encode_dtmf_options(record.options)}, {"report", {{"sample_rate", record.report.sample_rate},
            {"window_frames", record.report.window_frames}, {"events", std::move(events)}}}};
}

RecordedDtmfAnalysis decode_dtmf_analysis(const Json& value) {
    const auto& data = value.at("report");
    DtmfAnalysisReport report{bounded_natural<int>(data.at("sample_rate")), natural(data.at("window_frames")), {}};
    for (const auto& event : data.at("events").get_ref<const Json::array_t&>()) {
        const auto& symbol = event.at("symbol").get_ref<const std::string&>();
        if (symbol.size() != 1) throw Error(ErrorCode::format, "Expected a single DTMF symbol");
        report.events.push_back({symbol.front(), decode_frame_range(event.at("frames")), event.at("pair_energy_fraction").get<double>()});
    }
    return {value.at("id").get<std::string>(), decode_slice(value.at("slice")), decode_analyzer(value.at("analyzer")),
        decode_dtmf_options(value.at("options")), std::move(report)};
}

bool valid_dtmf_analysis(const RecordedDtmfAnalysis& record) {
    const auto& report = record.report;
    const auto window = detail::dtmf_window_frames(record.options, report.sample_rate);
    if (!window || report.window_frames != *window) return false;
    auto previous_end = record.slice.frames.begin;
    for (const auto& event : report.events) {
        const auto& frames = event.frames;
        if (detail::dtmf_symbols.find(event.symbol) == std::string_view::npos || frames.begin < previous_end ||
            frames.end <= frames.begin || frames.end > record.slice.frames.end ||
            (frames.begin - record.slice.frames.begin) % *window || (frames.end - record.slice.frames.begin) % *window ||
            (frames.end - frames.begin) / *window < record.options.minimum_consecutive_windows ||
            !(event.pair_energy_fraction >= record.options.minimum_pair_energy_fraction && event.pair_energy_fraction <= 1)) {
            return false;
        }
        previous_end = frames.end;
    }
    return true;
}

bool valid_wave_container(const WaveContainerInspection& report, std::uint64_t file_bytes) {
    const auto& structure = report.structure;
    const auto declared = structure.declared_file_size;
    if (structure.container < WaveContainer::riff || structure.container > WaveContainer::bw64 ||
        declared < 12 || declared > file_bytes || structure.trailing_bytes != file_bytes - declared) return false;
    std::uint64_t offset = 12;
    auto bext = report.bext.begin();
    for (const auto& chunk : structure.chunks) {
        if (declared - offset < 8 || chunk.id.size() != 4 || chunk.data_offset != offset + 8 ||
            chunk.size > declared - chunk.data_offset || (chunk.size & 1) > declared - chunk.data_offset - chunk.size) return false;
        offset = chunk.data_offset + chunk.size + (chunk.size & 1);
        if (chunk.id != "bext") continue;
        if (bext == report.bext.end() || bext->chunk != chunk || chunk.size < 602 ||
            bext->coding_history.size() > chunk.size - 602 || (bext->version == 0 && bext->umid) ||
            bext->loudness.has_value() != (bext->version >= 2)) return false;
        if (bext->loudness && !std::ranges::all_of(bwf_loudness_fields, [&](const auto& field) {
            const auto& reading = (*bext->loudness).*(field.second);
            return !reading || std::isfinite(*reading);
        })) return false;
        ++bext;
    }
    return offset == declared && bext == report.bext.end();
}

bool valid_mp3_stream(const Mp3StreamProfile& stream, std::uint64_t file_bytes) {
    const std::uint64_t tag_bytes = stream.has_id3v1 ? 128 : 0;
    if (stream.version < Mp3MpegVersion::mpeg1 || stream.version > Mp3MpegVersion::mpeg25 || stream.sample_rate <= 0 ||
        (stream.channels != 1 && stream.channels != 2) || !stream.audio_frames || !valid_digest(stream.mpeg_audio_sha256) ||
        tag_bytes > file_bytes || stream.audio_end_offset > file_bytes - tag_bytes ||
        stream.first_audio_offset >= stream.audio_end_offset || stream.id3v2_bytes > stream.first_audio_offset ||
        stream.unparsed_prefix_bytes > stream.first_audio_offset - stream.id3v2_bytes ||
        stream.unparsed_suffix_bytes != file_bytes - tag_bytes - stream.audio_end_offset) return false;
    auto remaining = stream.audio_frames;
    for (const auto& [rate, frames] : stream.bitrate_histogram_kbps) {
        if (rate <= 0 || !frames || frames > remaining) return false;
        remaining -= frames;
    }
    return remaining == 0;
}

bool valid_encoding_report(const RecordedEncodingInspection& record, std::uint64_t source_bytes,
    std::optional<std::uint64_t> reference_bytes) {
    if (const auto* wave = std::get_if<WaveContainerInspection>(&record.report)) {
        return !reference_bytes && valid_wave_container(*wave, source_bytes);
    }
    if (const auto* mp3 = std::get_if<Mp3EncodingInspection>(&record.report)) {
        return !reference_bytes && valid_mp3_stream(mp3->stream, source_bytes) &&
            mp3->bandwidth_finding >= Mp3BandwidthFinding::inconclusive && mp3->bandwidth_finding <= Mp3BandwidthFinding::early_cutoff &&
            mp3->cutoff_hz.has_value() == mp3->cutoff_drop_db.has_value() &&
            (!mp3->cutoff_hz || (std::isfinite(*mp3->cutoff_hz) && std::isfinite(*mp3->cutoff_drop_db))) &&
            (mp3->cutoff_hz || mp3->bandwidth_finding == Mp3BandwidthFinding::inconclusive);
    }
    const auto& comparison = std::get<Mp3EncodingComparison>(record.report);
    const auto coverage_valid = [](double value) { return value >= 0 && value <= 1; };
    return reference_bytes && valid_mp3_stream(comparison.reference, *reference_bytes) &&
        valid_mp3_stream(comparison.examined, source_bytes) &&
        comparison.relationship >= Mp3EncodingRelationship::inconclusive &&
        comparison.relationship <= Mp3EncodingRelationship::matching_content_different_encoding &&
        coverage_valid(comparison.reference_coverage) && coverage_valid(comparison.examined_coverage);
}

bool valid_spectrogram(const Spectrogram& result, const FourierOptions& options, FrameRange slice) {
    if (!valid_fourier(options) || result.settings != options || result.scale != options.scale ||
        !(std::isfinite(result.bin_width_hz) && result.bin_width_hz > 0)) return false;
    const auto frames = slice.end - slice.begin;
    const auto windows = 1 + (frames > options.window_size ? (frames - options.window_size) / options.hop_size : 0);
    const auto bands = options.window_size / 2 + 1;
    if (result.bins_per_frame != bands || result.window_start_frames.size() != windows ||
        result.bins.size() % bands != 0 || result.bins.size() / bands != windows) return false;
    for (std::size_t i = 0; i < result.window_start_frames.size(); ++i) {
        if (result.window_start_frames[i] != slice.begin + static_cast<std::uint64_t>(i) * options.hop_size) return false;
    }
    return std::ranges::all_of(result.bins, [](float value) { return std::isfinite(value) && value >= 0; });
}

bool valid_waveform(const std::vector<WaveformPoint>& points, const WaveformSettings& settings, FrameRange slice) {
    if (!settings.max_points || slice.begin >= slice.end) return false;
    const auto width = 1 + (slice.end - slice.begin - 1) / settings.max_points;
    auto cursor = slice.begin;
    for (const auto& point : points) {
        if (cursor >= slice.end || point.frames.begin != cursor ||
            point.frames.end != cursor + std::min(width, slice.end - cursor) ||
            !std::isfinite(point.min) || !std::isfinite(point.max) || point.min > point.max ||
            !std::isfinite(point.rms) || point.rms < 0) return false;
        cursor = point.frames.end;
    }
    return cursor == slice.end;
}

bool valid_spectral_peaks(const SpectralPeaksReport& result, const SpectralPeaksSettings& settings) {
    if (!valid_fourier(settings.fourier) || result.scale != settings.fourier.scale ||
        !(std::isfinite(result.bin_width_hz) && result.bin_width_hz > 0)) return false;
    const auto nyquist = result.bin_width_hz * static_cast<double>(settings.fourier.window_size / 2);
    const auto expected_band = settings.band.value_or(FrequencyBand{0, nyquist});
    if (!std::isfinite(nyquist) || !std::isfinite(result.band.low_hz) || !std::isfinite(result.band.high_hz) ||
        result.band.low_hz < 0 || result.band.low_hz >= result.band.high_hz ||
        result.band.low_hz != expected_band.low_hz || result.band.high_hz != expected_band.high_hz ||
        result.peaks.size() > settings.max_peaks) return false;
    return std::ranges::all_of(result.peaks, [&](const SpectralPeak& peak) {
        return std::isfinite(peak.frequency_hz) && peak.frequency_hz > 0 && peak.frequency_hz < nyquist &&
            peak.frequency_hz >= result.band.low_hz && peak.frequency_hz <= result.band.high_hz &&
            std::isfinite(peak.value) && peak.value >= 0;
    }) && std::ranges::is_sorted(result.peaks, std::ranges::greater{}, &SpectralPeak::value);
}

bool valid_signal_stats(const SignalStats& stats, std::uint64_t frames) {
    return stats.frames == frames && stats.full_scale_samples <= frames && std::isfinite(stats.peak) && stats.peak >= 0 &&
        std::isfinite(stats.rms) && stats.rms >= 0 && std::isfinite(stats.dc_offset);
}

bool valid_measurements(const RecordedAnalysis& item) {
    if (item.settings.index() != item.measurements.index()) return false;
    const auto frames = item.slice.frames.end - item.slice.frames.begin;
    if (const auto* config = std::get_if<StatsSettings>(&item.settings)) {
        const auto& result = std::get<SignalStats>(item.measurements);
        return item.analyzer.id == "signal_stats" && detail::valid_full_scale_threshold(config->full_scale_threshold) &&
            valid_signal_stats(result, frames);
    }
    if (const auto* config = std::get_if<FourierOptions>(&item.settings)) {
        const auto& result = std::get<Spectrum>(item.measurements);
        return item.analyzer.id == "spectrum" && valid_fourier(*config) && result.scale == config->scale
            && result.bins.size() == config->window_size / 2 + 1 && std::isfinite(result.bin_width_hz) && result.bin_width_hz > 0
            && std::ranges::all_of(result.bins, [](double bin) { return std::isfinite(bin) && bin >= 0; });
    }
    if (const auto* config = std::get_if<SpectrogramSettings>(&item.settings)) {
        return item.analyzer.id == "spectrogram" &&
            valid_spectrogram(std::get<Spectrogram>(item.measurements), config->fourier, item.slice.frames);
    }
    if (const auto* config = std::get_if<WaveformSettings>(&item.settings)) {
        return item.analyzer.id == "waveform" &&
            valid_waveform(std::get<std::vector<WaveformPoint>>(item.measurements), *config, item.slice.frames);
    }
    if (const auto* config = std::get_if<SpectralPeaksSettings>(&item.settings)) {
        return item.analyzer.id == "spectral_peaks" &&
            valid_spectral_peaks(std::get<SpectralPeaksReport>(item.measurements), *config);
    }
    const auto& config = std::get<ScanOptions>(item.settings);
    const auto finite = [&](const auto& field) { return std::isfinite(config.*field.second); };
    return item.analyzer.id == "scan" && config.minimum_full_scale_frames && std::ranges::all_of(scan_doubles, finite)
        && std::ranges::all_of(std::get<std::vector<Finding>>(item.measurements), [&](const Finding& finding) {
            return finding.kind >= FindingKind::silence && finding.kind <= FindingKind::persistent_tone
                && finding.frames.begin >= item.slice.frames.begin && finding.frames.end <= item.slice.frames.end
                && finding.frames.begin < finding.frames.end && std::isfinite(finding.measurement)
                && (!finding.band || (std::isfinite(finding.band->low_hz) && std::isfinite(finding.band->high_hz)
                    && finding.band->low_hz >= 0 && finding.band->low_hz < finding.band->high_hz));
        });
}

} // namespace

namespace {

Json encode_plugin_reference(const std::optional<PluginReference>& reference) {
    if (!reference) return nullptr;
    return {{"source_sha256", reference->source_sha256}, {"stream_index", reference->stream_index},
        {"frames", reference->frames ? encode_frame_range(*reference->frames) : Json(nullptr)},
        {"channel", encode_channel(reference->channel)}};
}

std::optional<PluginReference> decode_plugin_reference(const Json& value) {
    if (value.is_null()) return {};
    PluginReference reference;
    reference.source_sha256 = value.at("source_sha256").get<std::string>();
    reference.stream_index = bounded_int(value.at("stream_index"));
    if (!value.at("frames").is_null()) reference.frames = decode_frame_range(value.at("frames"));
    reference.channel = decode_channel(value.at("channel"));
    return reference;
}

Json encode_plugin_analysis(const RecordedPluginAnalysis& record) {
    return {{"id", record.id}, {"plugin", record.plugin_id}, {"plugin_label", record.plugin_label}, {"plugin_version", record.plugin_version},
        {"plugin_sha256", nullable(record.plugin_sha256)}, {"slice", encode_slice(record.slice)},
        {"band", encode_band(record.band)}, {"regions", detail::regions_json(record.regions)},
        {"reference", encode_plugin_reference(record.reference)}, {"parameters", detail::parameters_json(record.parameters)},
        {"analyzer", encode_analyzer(record.analyzer)}, {"result", detail::result_json(record.result)}};
}

RecordedPluginAnalysis decode_plugin_analysis(const Json& value) {
    RecordedPluginAnalysis record;
    record.id = value.at("id").get<std::string>();
    record.plugin_id = value.at("plugin").get<std::string>();
    record.plugin_label = value.at("plugin_label").get<std::string>();
    record.plugin_version = value.at("plugin_version").get<std::string>();
    record.plugin_sha256 = optional_field<std::string>(value, "plugin_sha256");
    record.slice = decode_slice(value.at("slice"));
    record.band = decode_band(value.at("band"));
    record.regions = detail::regions_from(value.at("regions"));
    record.reference = decode_plugin_reference(value.at("reference"));
    record.parameters = detail::parameters_from(value.at("parameters"));
    record.analyzer = decode_analyzer(value.at("analyzer"));
    record.result = detail::result_from(value.at("result"));
    return record;
}

Json encode_processing_step(const ProcessingStep& step) {
    return {{"plugin", step.plugin_id}, {"plugin_label", step.plugin_label}, {"plugin_version", step.plugin_version}, {"plugin_sha256", nullable(step.plugin_sha256)},
        {"parameters", detail::parameters_json(step.parameters)}, {"band", encode_band(step.band)},
        {"regions", detail::regions_json(step.regions)}, {"reference", encode_plugin_reference(step.reference)}};
}

ProcessingStep decode_processing_step(const Json& value) {
    ProcessingStep step;
    step.plugin_id = value.at("plugin").get<std::string>();
    step.plugin_label = value.at("plugin_label").get<std::string>();
    step.plugin_version = value.at("plugin_version").get<std::string>();
    step.plugin_sha256 = optional_field<std::string>(value, "plugin_sha256");
    step.parameters = detail::parameters_from(value.at("parameters"));
    step.band = decode_band(value.at("band"));
    step.regions = detail::regions_from(value.at("regions"));
    step.reference = decode_plugin_reference(value.at("reference"));
    return step;
}

Json encode_processed_excerpt(const RecordedProcessedExcerpt& record) {
    Json chain = Json::array();
    for (const auto& step : record.chain) chain.push_back(encode_processing_step(step));
    return {{"id", record.id}, {"slice", encode_slice(record.slice)}, {"chain", std::move(chain)},
        {"analyzer", encode_analyzer(record.analyzer)}, {"path", utf8_path(record.relative_path, true)},
        {"sha256", record.sha256}, {"byte_size", record.byte_size}, {"sample_rate", record.sample_rate},
        {"frames", record.frames}};
}

RecordedProcessedExcerpt decode_processed_excerpt(const Json& value) {
    RecordedProcessedExcerpt record;
    record.id = value.at("id").get<std::string>();
    record.slice = decode_slice(value.at("slice"));
    for (const auto& step : value.at("chain").get_ref<const Json::array_t&>()) record.chain.push_back(decode_processing_step(step));
    record.analyzer = decode_analyzer(value.at("analyzer"));
    const auto& path = value.at("path").get_ref<const std::string&>();
    record.relative_path = std::filesystem::path(std::u8string(path.begin(), path.end()));
    record.sha256 = value.at("sha256").get<std::string>();
    record.byte_size = natural(value.at("byte_size"));
    record.sample_rate = bounded_int(value.at("sample_rate"));
    record.frames = natural(value.at("frames"));
    return record;
}

bool valid_plugin_band(const std::optional<FrequencyBand>& band) {
    return !band || (std::isfinite(band->low_hz) && std::isfinite(band->high_hz) && band->low_hz >= 0 && band->low_hz < band->high_hz);
}

bool valid_plugin_regions(std::span<const TimeFrequencyRegion> regions) {
    return std::ranges::all_of(regions, [](const TimeFrequencyRegion& region) {
        return region.frames.begin < region.frames.end && valid_plugin_band(region.band);
    });
}

bool valid_plugin_result(const PluginResult& result) {
    return std::ranges::all_of(result.events, [](const PluginEvent& event) {
        return !event.kind.empty() && event.frames.begin <= event.frames.end && valid_plugin_band(event.band)
            && (!event.related || event.related->begin <= event.related->end);
    }) && std::ranges::all_of(result.series, [](const PluginSeries& series) { return series.x.size() == series.y.size(); })
        && std::ranges::all_of(result.metrics, [](const PluginMetric& metric) { return !metric.id.empty(); });
}

bool has_recorded_result(const CaseDocument& d, std::string_view id) {
    const auto in = [id](const auto& records) { return std::ranges::any_of(records, [id](const auto& r) { return r.id == id; }); };
    return in(d.analyses) || in(d.channel_stats) || in(d.discontinuity_inspections) || in(d.comparisons)
        || in(d.encoding_inspections) || in(d.lsb_inspections) || in(d.enf_analyses) || in(d.dtmf_analyses)
        || in(d.c2pa_verifications) || in(d.speech_detections) || in(d.excerpts) || in(d.filtered_excerpts)
        || in(d.plugin_analyses) || in(d.processed_excerpts);
}

} // namespace

void detail::validate_case(const CaseDocument& document) {
    std::map<std::string_view, const SourceFile*> sources;
    for (const auto& source : document.sources) {
        if (!valid_digest(source.sha256) || source.path.empty() || !sources.emplace(source.sha256, &source).second) {
            throw Error(ErrorCode::format, "Invalid or duplicate case source");
        }
        std::set<int> streams;
        for (const auto& track : source.media.audio_tracks) {
            if (track.stream_index < 0 || track.channels < 0 || track.sample_rate < 0
                || !streams.insert(track.stream_index).second) throw Error(ErrorCode::format, "Invalid case audio track");
        }
    }
    std::set<std::string_view> ids;
    for (const auto& item : document.annotations) {
        const auto source = sources.find(item.source_sha256);
        if (item.id.empty() || !ids.insert(item.id).second || source == sources.end() || item.frames.begin > item.frames.end) {
            throw Error(ErrorCode::format, "Invalid case annotation");
        }
        const auto& tracks = source->second->media.audio_tracks;
        const auto track = std::ranges::find(tracks, item.stream_index, &AudioTrack::stream_index);
        if (track == tracks.end()) throw Error(ErrorCode::format, "Annotation refers to an unknown track");
        if (!valid_channel(item.channel, track->channels)) throw Error(ErrorCode::format, "Invalid annotation channel");
        if (item.band && (!std::isfinite(item.band->low_hz) || !std::isfinite(item.band->high_hz)
            || item.band->low_hz < 0 || item.band->low_hz >= item.band->high_hz
            || (track->sample_rate > 0 && item.band->high_hz > track->sample_rate / 2.0))) {
            throw Error(ErrorCode::format, "Invalid annotation frequency range");
        }
        if (item.fourier && !valid_fourier(*item.fourier)) {
            throw Error(ErrorCode::format, "Invalid annotation Fourier settings");
        }
    }
    for (const auto& entry : document.history) {
        if (entry.operation.empty() || entry.timestamp_utc.empty()
            || (!entry.source_sha256.empty() && !sources.contains(entry.source_sha256))) {
            throw Error(ErrorCode::format, "Invalid analysis history entry");
        }
    }

    const auto validate_slice = [&](const AnalysisSlice& slice) -> const AudioTrack& {
        const auto source = sources.find(slice.source_sha256);
        if (source == sources.end() || slice.frames.begin >= slice.frames.end) {
            throw Error(ErrorCode::format, "Invalid case analysis slice");
        }
        const auto& tracks = source->second->media.audio_tracks;
        const auto track = std::ranges::find(tracks, slice.stream_index, &AudioTrack::stream_index);
        if (track == tracks.end() || !valid_channel(slice.channel, track->channels)) {
            throw Error(ErrorCode::format, "Case analysis slice refers to an invalid track or channel");
        }
        return *track;
    };

    std::map<std::string_view, const CaseExcerpt*> excerpts;
    std::set<std::filesystem::path> paths;
    for (const auto& clip : document.excerpts) {
        const auto& track = validate_slice(clip.slice);
        const auto& path = clip.relative_path;
        if (clip.id.empty() || !excerpts.emplace(clip.id, &clip).second || !valid_digest(clip.sha256) || !clip.byte_size
            || clip.sample_rate <= 0 || (track.sample_rate && clip.sample_rate != track.sample_rate)
            || !detail::is_case_relative_path(path) || !paths.insert(path.lexically_normal()).second) {
            throw Error(ErrorCode::format, "Invalid or duplicate case excerpt");
        }
        if (clip.derivation) {
            const auto& derivation = *clip.derivation;
            const auto& analyzer = derivation.analyzer;
            if (derivation.source_channels <= 0 || !valid_channel(clip.slice.channel, derivation.source_channels) ||
                analyzer.id != "excerpt_export" || !analyzer.revision || analyzer.library_version.empty() || analyzer.decoder_version.empty()) {
                throw Error(ErrorCode::format, "Invalid case excerpt derivation metadata");
            }
        }
    }
    ids.clear();
    for (const auto& record : document.filtered_excerpts) {
        const auto& track = validate_slice(record.slice);
        const auto& band = record.band;
        if (record.id.empty() || !ids.insert(record.id).second || record.analyzer.id != "filtered_excerpt" ||
            !record.analyzer.revision || record.analyzer.library_version.empty() || record.analyzer.decoder_version.empty() ||
            !valid_digest(record.sha256) || record.sample_rate <= 0 || (track.sample_rate && track.sample_rate != record.sample_rate) ||
            !std::isfinite(band.low_hz) || !std::isfinite(band.high_hz) || band.low_hz < 0 || band.low_hz >= band.high_hz ||
            band.high_hz > record.sample_rate / 2.0 || !detail::is_case_relative_path(record.relative_path) ||
            !paths.insert(record.relative_path.lexically_normal()).second) {
            throw Error(ErrorCode::format, "Invalid or duplicate filtered case excerpt");
        }
        if (record.excerpt_id) {
            const auto excerpt = excerpts.find(*record.excerpt_id);
            if (excerpt == excerpts.end() || excerpt->second->slice != record.slice || excerpt->second->sample_rate != record.sample_rate) {
                throw Error(ErrorCode::format, "The filtered excerpt refers to an unrelated input excerpt");
            }
        }
    }
    ids.clear();
    for (const auto& record : document.channel_stats) {
        const auto source = sources.find(record.source_sha256);
        if (record.id.empty() || !ids.insert(record.id).second || source == sources.end() || record.frames.begin >= record.frames.end ||
            record.analyzer.id != "channel_stats" || !record.analyzer.revision || record.analyzer.library_version.empty() ||
            record.analyzer.decoder_version.empty() || !detail::valid_full_scale_threshold(record.settings.full_scale_threshold) ||
            record.channels.empty() || !std::ranges::all_of(record.channels, [&](const SignalStats& stats) {
                return valid_signal_stats(stats, record.frames.end - record.frames.begin);
            })) {
            throw Error(ErrorCode::format, "Invalid or duplicate recorded channel statistics");
        }
        const auto& tracks = source->second->media.audio_tracks;
        if (std::ranges::find(tracks, record.stream_index, &AudioTrack::stream_index) == tracks.end()) {
            throw Error(ErrorCode::format, "The channel statistics refer to an unknown track");
        }
    }
    ids.clear();
    for (const auto& analysis : document.analyses) {
        validate_slice(analysis.slice);
        if (analysis.id.empty() || !ids.insert(analysis.id).second || !analysis.analyzer.revision
            || analysis.analyzer.library_version.empty() || analysis.analyzer.decoder_version.empty() || !valid_measurements(analysis)) {
            throw Error(ErrorCode::format, "Invalid or duplicate reproducible analysis");
        }
        if (analysis.excerpt_id) {
            const auto excerpt = excerpts.find(*analysis.excerpt_id);
            if (excerpt == excerpts.end() || excerpt->second->slice != analysis.slice) {
                throw Error(ErrorCode::format, "The analysis refers to an unrelated excerpt");
            }
        }
    }
    ids.clear();
    for (const auto& record : document.speech_detections) {
        validate_slice(record.slice);
        if (record.id.empty() || !ids.insert(record.id).second || record.analyzer.id != "synthetic_speech" ||
            !record.analyzer.revision || record.analyzer.library_version.empty() || record.analyzer.decoder_version.empty() ||
            record.onnx_runtime_version.empty() || record.model_id.empty() || record.model_version.empty() ||
            !valid_digest(record.model_sha256) || !detail::valid_model_thresholds(record.thresholds.lower, record.thresholds.higher)) {
            throw Error(ErrorCode::format, "Invalid or duplicate speech detection");
        }
        if (record.excerpt_id) {
            const auto excerpt = excerpts.find(*record.excerpt_id);
            if (excerpt == excerpts.end() || excerpt->second->slice != record.slice) {
                throw Error(ErrorCode::format, "The speech detection refers to an unrelated excerpt");
            }
        }
        const auto valid_score = [](double score) { return score >= 0 && score <= 1; };
        const auto& result = record.result;
        if (result.assessment < ModelAssessment::inconclusive || result.assessment > ModelAssessment::higher_score ||
            (result.score && !valid_score(*result.score)) ||
            (!result.score && (result.assessment != ModelAssessment::inconclusive || !result.segments.empty())) ||
            !std::ranges::all_of(result.segments, [&](const ScoredSegment& segment) {
                return segment.frames.begin >= record.slice.frames.begin && segment.frames.begin < segment.frames.end &&
                    segment.frames.end <= record.slice.frames.end && valid_score(segment.score);
            })) {
            throw Error(ErrorCode::format, "Invalid recorded speech score or segment");
        }
    }
    ids.clear();
    for (const auto& record : document.discontinuity_inspections) {
        const auto source = sources.find(record.source_sha256);
        if (record.id.empty() || !ids.insert(record.id).second || source == sources.end() ||
            record.analyzer.id != "discontinuities" || !record.analyzer.revision ||
            record.analyzer.library_version.empty() || record.analyzer.decoder_version.empty() ||
            !detail::valid_discontinuity_thresholds(record.options) ||
            !valid_discontinuity_report(record.report, record.options.decode)) {
            throw Error(ErrorCode::format, "Invalid or duplicate recorded discontinuity inspection");
        }
        const auto& tracks = source->second->media.audio_tracks;
        if (std::ranges::find(tracks, record.report.source.track.stream_index, &AudioTrack::stream_index) == tracks.end()) {
            throw Error(ErrorCode::format, "The discontinuity inspection refers to an unknown track");
        }
    }
    ids.clear();
    const auto valid_comparison_input = [&](const CaseComparisonInput& input, ChannelSelection channel) {
        const auto source = sources.find(input.source_sha256);
        if (source == sources.end() || !input.decode.stream_index ||
            (input.decode.max_frames && input.frames_decoded > *input.decode.max_frames)) return false;
        const auto& tracks = source->second->media.audio_tracks;
        const auto track = std::ranges::find(tracks, *input.decode.stream_index, &AudioTrack::stream_index);
        return track != tracks.end() && valid_channel(channel, track->channels);
    };
    for (const auto& record : document.comparisons) {
        if (record.id.empty() || !ids.insert(record.id).second || record.analyzer.id != "recording_comparison" ||
            !record.analyzer.revision || record.analyzer.library_version.empty() || record.analyzer.decoder_version.empty() ||
            !detail::valid_comparison_options(record.options) ||
            !valid_comparison_input(record.reference, record.options.reference_channel) ||
            !valid_comparison_input(record.compared, record.options.compared_channel) || !valid_comparison_report(record)) {
            throw Error(ErrorCode::format, "Invalid or duplicate recorded comparison");
        }
    }
    ids.clear();
    for (const auto& record : document.encoding_inspections) {
        const auto source = sources.find(record.source_sha256);
        const auto index = record.report.index();
        if (record.id.empty() || !ids.insert(record.id).second || source == sources.end() ||
            index >= detail::encoding_analyzer_ids.size() || record.analyzer.id != detail::encoding_analyzer_ids[index] ||
            !record.analyzer.revision || record.analyzer.library_version.empty() || record.analyzer.decoder_version.empty()) {
            throw Error(ErrorCode::format, "Invalid or duplicate recorded encoding inspection");
        }
        std::optional<std::uint64_t> reference_bytes;
        if (record.reference_sha256) {
            const auto reference = sources.find(*record.reference_sha256);
            if (reference == sources.end()) throw Error(ErrorCode::format, "Unknown recorded MP3 reference source");
            reference_bytes = reference->second->byte_size;
        }
        if (!valid_encoding_report(record, source->second->byte_size, reference_bytes)) {
            throw Error(ErrorCode::format, "Invalid recorded container or encoding report");
        }
    }
    ids.clear();
    for (const auto& record : document.lsb_inspections) {
        const auto source = sources.find(record.source_sha256);
        if (record.id.empty() || !ids.insert(record.id).second || source == sources.end() ||
            record.analyzer.id != "wave_lsb" || !record.analyzer.revision || record.analyzer.library_version.empty() ||
            !valid_lsb_report(record.report, source->second->byte_size)) {
            throw Error(ErrorCode::format, "Invalid or duplicate recorded LSB inspection");
        }
    }
    ids.clear();
    for (const auto& record : document.enf_analyses) {
        validate_slice(record.slice);
        if (record.id.empty() || !ids.insert(record.id).second || record.analyzer.id != "enf" ||
            !record.analyzer.revision || record.analyzer.library_version.empty() || record.analyzer.decoder_version.empty() ||
            !valid_enf_analysis(record)) {
            throw Error(ErrorCode::format, "Invalid or duplicate recorded ENF analysis");
        }
    }
    ids.clear();
    for (const auto& record : document.dtmf_analyses) {
        validate_slice(record.slice);
        if (record.id.empty() || !ids.insert(record.id).second || record.analyzer.id != "dtmf" ||
            !record.analyzer.revision || record.analyzer.library_version.empty() || record.analyzer.decoder_version.empty() ||
            !valid_dtmf_analysis(record)) {
            throw Error(ErrorCode::format, "Invalid or duplicate recorded DTMF analysis");
        }
    }
    ids.clear();
    for (const auto& record : document.c2pa_verifications) {
        static_cast<void>(provenance_status_name(record.status));
        if (record.id.empty() || !ids.insert(record.id).second || !sources.contains(record.source_sha256)) {
            throw Error(ErrorCode::format, "Invalid or duplicate C2PA verification");
        }
        if (record.sidecar && (!detail::is_case_relative_path(record.sidecar->relative_path) ||
            !valid_digest(record.sidecar->sha256))) {
            throw Error(ErrorCode::format, "Invalid C2PA sidecar path or SHA-256");
        }
        if ((record.sidecar && record.origin != ProvenanceOrigin::sidecar) ||
            (!record.sidecar && record.origin && record.origin != ProvenanceOrigin::embedded)) {
            throw Error(ErrorCode::format, "Recorded C2PA origin does not match the sidecar reference");
        }
        if ((record.status == ProvenanceStatus::valid_trusted || record.status == ProvenanceStatus::valid_untrusted) &&
            (!record.active_manifest || record.active_manifest->empty())) {
            throw Error(ErrorCode::format, "A valid C2PA verification must identify its active manifest");
        }
    }
    ids.clear();
    for (const auto& record : document.plugin_analyses) {
        if (record.slice.frames.begin != 0 || record.slice.frames.end != 0) {
            validate_slice(record.slice);
        } else if (!sources.contains(record.slice.source_sha256)) {
            throw Error(ErrorCode::format, "The plugin analysis refers to an unknown source");
        }
        if (record.id.empty() || !ids.insert(record.id).second || record.plugin_id.empty() || record.plugin_version.empty()
            || record.analyzer.id != "plugin:" + record.plugin_id || record.analyzer.library_version.empty()
            || (record.plugin_sha256 && !valid_digest(*record.plugin_sha256)) || !valid_plugin_band(record.band)
            || !valid_plugin_regions(record.regions) || !valid_plugin_result(record.result)
            || (record.reference && !sources.contains(record.reference->source_sha256))) {
            throw Error(ErrorCode::format, "Invalid or duplicate plugin analysis");
        }
    }
    ids.clear();
    for (const auto& record : document.processed_excerpts) {
        validate_slice(record.slice);
        const auto steps_valid = std::ranges::all_of(record.chain, [&](const ProcessingStep& step) {
            return !step.plugin_id.empty() && !step.plugin_version.empty() && (!step.plugin_sha256 || valid_digest(*step.plugin_sha256))
                && valid_plugin_band(step.band) && valid_plugin_regions(step.regions)
                && (!step.reference || sources.contains(step.reference->source_sha256));
        });
        if (record.id.empty() || !ids.insert(record.id).second || record.chain.empty() || !steps_valid
            || record.analyzer.id != "processed_excerpt" || !valid_digest(record.sha256) || record.sample_rate <= 0
            || record.frames != record.slice.frames.end - record.slice.frames.begin
            || !detail::is_case_relative_path(record.relative_path) || !paths.insert(record.relative_path.lexically_normal()).second) {
            throw Error(ErrorCode::format, "Invalid or duplicate processed excerpt");
        }
    }
    std::set<std::string_view> excluded;
    for (const auto& id : document.report.excluded_results) {
        if (id.empty() || !excluded.insert(id).second || !has_recorded_result(document, id)) {
            throw Error(ErrorCode::format, "Report settings exclude an unknown or duplicate result");
        }
    }
}

namespace {

std::string escape_html(std::string_view input) {
    std::string result;
    for (const char c : input) {
        switch (c) {
        case '&': result += "&amp;"; break;
        case '<': result += "&lt;"; break;
        case '>': result += "&gt;"; break;
        case '"': result += "&quot;"; break;
        case '\'': result += "&#39;"; break;
        default: result += c; break;
        }
    }
    return result;
}

void render_channel_selection(std::ostream& report, ChannelSelection channel, int source_channels = 0) {
    switch (channel.mode) {
    case ChannelMode::single:
        report << "Single channel " << channel.channel;
        break;
    case ChannelMode::average:
        report << "Average of all decoded channels";
        if (source_channels > 0) {
            report << " (0";
            if (source_channels > 1) report << "&ndash;" << source_channels - 1;
            report << ")";
        }
        break;
    case ChannelMode::difference:
        report << "Difference (channel " << channel.channel << " minus channel " << channel.other_channel << ")";
        break;
    }
}

void render_scan_findings(std::ostream& report, const std::vector<Finding>& findings) {
    constexpr std::array<std::string_view, 5> labels{"Silence", "Full scale", "Level jump", "Spectral change", "Persistent tone"};
    if (findings.empty()) {
        report << "<p>No anomalies detected with these thresholds.</p>";
        return;
    }
    report << "<table class=\"report-table\"><thead><tr><th scope=\"col\">Type</th><th scope=\"col\">Source frames</th>"
        << "<th scope=\"col\">Frequency band (Hz)</th><th scope=\"col\">Measurement</th></tr></thead><tbody>";
    for (const auto& finding : findings) {
        report << "<tr><th scope=\"row\">" << labels[static_cast<std::size_t>(finding.kind)] << "</th><td>["
            << finding.frames.begin << ", " << finding.frames.end << ")</td><td>";
        if (finding.band) {
            report << Json(finding.band->low_hz).dump() << "&ndash;" << Json(finding.band->high_hz).dump();
        } else {
            report << "&mdash;";
        }
        report << "</td><td>" << Json(finding.measurement).dump() << " " << escape_html(finding.unit()) << "</td></tr>";
    }
    report << "</tbody></table>";
}

void render_measurement_differences(std::ostream& report, const std::vector<ReplayMeasurementDifference>& differences) {
    const auto display = [](std::string_view value) {
        const auto encoded = encode_evidence_text(value);
        const bool has_control_bytes = std::ranges::any_of(value, [](unsigned char byte) {
            return byte < 0x20 && byte != '\n' && byte != '\r' && byte != '\t';
        });
        if (encoded.is_string() && !has_control_bytes) return escape_html(value);
        return escape_html(encoded.dump());
    };
    report << "<tr><td colspan=\"4\"><details open><summary>Measurement differences (" << differences.size()
        << ")</summary><table class=\"report-table replay-table replay-differences\"><thead><tr><th scope=\"col\">Field</th>"
        << "<th scope=\"col\">Recorded value</th><th scope=\"col\">Recalculated value</th>"
        << "<th scope=\"col\">Tolerance</th></tr></thead><tbody>";
    for (const auto& difference : differences) {
        report << "<tr><th scope=\"row\"><code>" << escape_html(difference.field) << "</code></th><td><code>"
            << display(difference.recorded_value) << "</code></td><td><code>" << display(difference.recalculated_value) << "</code></td><td>";
        if (difference.tolerance) report << "<code>" << Json(*difference.tolerance).dump() << "</code>";
        else report << "Exact";
        report << "</td></tr>";
    }
    report << "</tbody></table></details></td></tr>";
}

void render_replay_summary(std::ostream& report, const CaseReplayReport& replay) {
    constexpr std::array file_kinds{"Source", "Excerpt", "Filtered excerpt", "C2PA sidecar"};
    constexpr std::array file_statuses{"Verified", "Missing", "Mismatch", "Unreadable"};
    constexpr std::array analysis_statuses{"Matched", "Mismatch", "Blocked", "Unavailable", "Error"};
    constexpr std::array inputs{"Original source", "Verified excerpt"};
    const auto label = [](auto value, const auto& names) {
        const auto index = static_cast<std::size_t>(value);
        return index < names.size() ? names[index] : "Unknown";
    };
    const auto verified = std::ranges::count(replay.files, CaseFileStatus::verified, &CaseFileVerification::status);
    const auto matched = std::ranges::count(replay.analyses, CaseReplayStatus::matched, &CaseAnalysisReplay::status);
    report << "<section><h2>Full case replay</h2><p><strong>"
        << (replay.matches_recorded ? "Replay matches the recorded case" : "Replay found discrepancies")
        << "</strong> &middot; " << verified << "/" << replay.files.size() << " files verified &middot; "
        << matched << "/" << replay.analyses.size() << " analyses matched</p>";

    if (!replay.files.empty()) {
        report << "<h3>File verification</h3><table class=\"report-table replay-table replay-files\"><thead><tr>"
            << "<th scope=\"col\">File</th><th scope=\"col\">Status</th><th scope=\"col\">SHA-256</th>"
            << "<th scope=\"col\">Details</th></tr></thead><tbody>";
        for (const auto& file : replay.files) {
            report << "<tr><th scope=\"row\">" << escape_html(utf8_path(file.path, true)) << "<small>" << label(file.kind, file_kinds);
            if (file.kind != CaseFileKind::source) report << " &middot; " << escape_html(file.id);
            report << "</small></th><td>" << label(file.status, file_statuses) << "</td><td>Expected <code>"
                << escape_html(file.expected_sha256) << "</code><br>Observed ";
            if (file.actual_sha256) {
                report << "<code>" << escape_html(*file.actual_sha256) << "</code>";
            } else {
                report << "Unavailable";
            }
            report << "</td><td>" << escape_html(file.detail) << "</td></tr>";
        }
        report << "</tbody></table>";
    }

    if (!replay.analyses.empty()) {
        report << "<h3>Analysis results</h3><table class=\"report-table replay-table replay-analyses\"><thead><tr>"
            << "<th scope=\"col\">Analysis</th><th scope=\"col\">Input</th><th scope=\"col\">Status</th>"
            << "<th scope=\"col\">Details</th></tr></thead><tbody>";
        for (const auto& analysis : replay.analyses) {
            report << "<tr><th scope=\"row\">" << escape_html(analysis.id) << "<small>" << escape_html(analysis.analyzer)
                << "</small></th><td>" << (analysis.input ? label(*analysis.input, inputs) : "&mdash;") << "</td><td>"
                << label(analysis.status, analysis_statuses) << "</td><td>" << escape_html(analysis.detail) << "</td></tr>";
            if (!analysis.differences.empty()) render_measurement_differences(report, analysis.differences);
        }
        report << "</tbody></table>";
    }
    report << "</section>";
}

std::string relative_media_url(const std::filesystem::path& path) {
    constexpr std::string_view unescaped = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~/";
    constexpr std::string_view hex = "0123456789ABCDEF";
    std::string result = "./";
    for (const unsigned char byte : utf8_path(path, true)) {
        if (unescaped.find(static_cast<char>(byte)) != std::string_view::npos) {
            result += static_cast<char>(byte);
        } else {
            result += '%';
            result += hex[byte >> 4];
            result += hex[byte & 15];
        }
    }
    return result;
}

std::uint32_t little_endian(std::span<const std::uint8_t> bytes) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < bytes.size(); ++i) value |= static_cast<std::uint32_t>(bytes[i]) << (8 * i);
    return value;
}

std::uint64_t little_endian_64(std::span<const std::uint8_t, 8> bytes) {
    return little_endian(bytes.first<4>()) | (std::uint64_t{little_endian(bytes.last<4>())} << 32);
}

void read_into(std::ifstream& file, std::span<std::uint8_t> bytes) {
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        throw Error(ErrorCode::io, "Cannot read requested WAV bytes");
    }
}

WaveStructure read_riff(std::ifstream& file, std::uint64_t size) {
    if (size < 12) throw Error(ErrorCode::format, "Incomplete RIFF header");
    std::array<std::uint8_t, 12> header{};
    read_into(file, header);
    const auto identifier = reinterpret_cast<const char*>(header.data());
    const std::string_view id(identifier, 4);
    if ((id != "RIFF" && id != "RF64" && id != "BW64") || std::string_view(identifier + 8, 4) != "WAVE") {
        throw Error(ErrorCode::unsupported, "Expected a little-endian RIFF/WAVE file");
    }
    const auto container = id == "RF64" ? WaveContainer::rf64 : id == "BW64" ? WaveContainer::bw64 : WaveContainer::riff;
    const bool extended = container != WaveContainer::riff;
    constexpr std::uint32_t extended_size = 0xffffffffU;
    std::uint64_t riff_size = little_endian(std::span(header).subspan(4, 4));
    std::optional<std::uint64_t> data_size;
    std::map<std::string, std::deque<std::uint64_t>> extended_chunks;
    if (extended) {
        if (riff_size != extended_size || size < 48) throw Error(ErrorCode::format, "Invalid RF64/BW64 header");
        std::array<std::uint8_t, 36> ds64{};
        read_into(file, ds64);
        const auto ds64_size = little_endian(std::span(ds64).subspan(4, 4));
        if (std::string_view(reinterpret_cast<const char*>(ds64.data()), 4) != "ds64" || ds64_size < 28 || ds64_size > size - 20) {
            throw Error(ErrorCode::format, "RF64/BW64 requires a leading ds64 chunk");
        }
        riff_size = little_endian_64(std::span(ds64).subspan<8, 8>());
        data_size = little_endian_64(std::span(ds64).subspan<16, 8>());
        const auto entries = little_endian(std::span(ds64).last(4));
        if (riff_size > size - 8 || riff_size < 12ULL + ds64_size || entries > (ds64_size - 28) / 12) {
            throw Error(ErrorCode::format, "Invalid RF64/BW64 ds64 size or table");
        }
        for (std::uint32_t i = 0; i < entries; ++i) {
            std::array<std::uint8_t, 12> entry{};
            read_into(file, entry);
            const std::string key(reinterpret_cast<const char*>(entry.data()), 4);
            extended_chunks[key].push_back(little_endian_64(std::span(entry).last<8>()));
        }
    }
    if (riff_size < 4 || riff_size > size - 8) throw Error(ErrorCode::format, "RIFF declared length exceeds input");
    const auto declared = riff_size + 8;
    WaveStructure result{declared, size - declared, {}, container};
    for (std::uint64_t offset = 12; offset < declared;) {
        detail::check_operation_cancelled();
        if (declared - offset < 8) throw Error(ErrorCode::format, "Incomplete RIFF chunk header");
        file.seekg(static_cast<std::streamoff>(offset));
        std::array<std::uint8_t, 8> chunk{};
        read_into(file, chunk);
        std::string name(reinterpret_cast<const char*>(chunk.data()), 4);
        std::uint64_t length = little_endian(std::span(chunk).last(4));
        if (extended && length == extended_size) {
            if (name == "data" && data_size) {
                length = *data_size;
            } else {
                auto match = extended_chunks.find(name);
                if (match == extended_chunks.end() || match->second.empty()) throw Error(ErrorCode::format, "Missing RF64/BW64 chunk size");
                length = match->second.front();
                match->second.pop_front();
            }
        }
        if (name == "data") data_size.reset();
        if (length > declared - offset - 8) throw Error(ErrorCode::format, "RIFF chunk exceeds container");
        const auto padded = length + (length & 1);
        if (padded > declared - offset - 8) throw Error(ErrorCode::format, "RIFF chunk exceeds container");
        result.chunks.push_back({std::move(name), offset + 8, length});
        offset += 8 + padded;
    }
    return result;
}

} // namespace

std::string sha256(const std::filesystem::path& path) {
    auto file = open_file(path);
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    return detail::sha256_stream(file, error ? std::nullopt : std::optional<std::uint64_t>{size});
}

std::string detail::sha256_stream(std::istream& file, std::optional<std::uint64_t> size) {
    Sha256 digest;
    std::array<std::uint8_t, 64 * 1024> buffer{};
    OperationCounter progress(OperationStage::hashing, OperationUnit::bytes, size, 4 * 1024 * 1024);
    std::uint64_t completed{};
    while (file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size())) || file.gcount()) {
        digest.update(std::span(buffer).first(static_cast<std::size_t>(file.gcount())));
        completed += static_cast<std::uint64_t>(file.gcount());
        progress.update(completed);
    }
    if (file.bad() || !file.eof()) throw Error(ErrorCode::io, "Cannot read file for SHA-256");
    progress.finish(completed);
    return digest.finish();
}

SourceFile register_source(const std::filesystem::path& path) {
    const auto size = file_size(path, ErrorCode::io);
    std::error_code error;
    const auto initial_time = std::filesystem::last_write_time(path, error);
    if (error) throw Error(ErrorCode::io, "Cannot read source modification time: " + error.message());
    auto result = SourceFile{path, sha256(path), size, probe(path)};
    const auto final_time = std::filesystem::last_write_time(path, error);
    if (error || final_time != initial_time || file_size(path, ErrorCode::integrity) != size) {
        throw Error(ErrorCode::integrity, "Source changed while it was being registered");
    }
    return result;
}

bool verify_source(const SourceFile& source) {
    return valid_digest(source.sha256) && file_size(source.path, ErrorCode::io) == source.byte_size
        && sha256(source.path) == source.sha256;
}

std::string serialize_case(const CaseDocument& document) {
    detail::validate_case(document);
    const bool has_channel_stats = !document.channel_stats.empty();
    const bool has_filtered_excerpts = !document.filtered_excerpts.empty();
    const bool has_spectral_peaks = std::ranges::any_of(document.analyses, [](const RecordedAnalysis& analysis) {
        return std::holds_alternative<SpectralPeaksSettings>(analysis.settings);
    });
    const bool has_waveform = std::ranges::any_of(document.analyses, [](const RecordedAnalysis& analysis) {
        return std::holds_alternative<WaveformSettings>(analysis.settings);
    });
    const bool has_spectrogram = std::ranges::any_of(document.analyses, [](const RecordedAnalysis& analysis) {
        return std::holds_alternative<SpectrogramSettings>(analysis.settings);
    });
    const bool has_dtmf = !document.dtmf_analyses.empty();
    const bool has_enf = !document.enf_analyses.empty();
    const bool has_lsb = !document.lsb_inspections.empty();
    const bool has_encoding = !document.encoding_inspections.empty();
    const bool has_comparisons = !document.comparisons.empty();
    const bool has_discontinuities = !document.discontinuity_inspections.empty();
    const bool has_speech = !document.speech_detections.empty();
    const bool has_c2pa = !document.c2pa_verifications.empty();
    const bool reproducible = !document.plugin_analyses.empty() || !document.processed_excerpts.empty() || has_channel_stats || has_filtered_excerpts || has_dtmf || has_enf || has_lsb || has_encoding ||
        has_comparisons || has_discontinuities || has_speech || has_c2pa || !document.excerpts.empty() || !document.analyses.empty();
    // Tags that are not UTF-8 need the byte-preserving form introduced by schema 7.
    const bool raw_tags = std::ranges::any_of(document.sources, [](const SourceFile& source) {
        return !tags_are_utf8(source.media.tags) || std::ranges::any_of(source.media.audio_tracks,
            [](const AudioTrack& track) { return !tags_are_utf8(track.tags); });
    });
    const bool has_information = !document.information.empty() || !document.report.is_default();
    const bool has_plugins = !document.plugin_analyses.empty() || !document.processed_excerpts.empty();
    const int version = has_plugins ? 17 : has_information ? 16 : has_channel_stats ? 15 : has_filtered_excerpts ? 14 : has_spectral_peaks ? 13 : has_waveform ? 12 : has_spectrogram ? 11 :
        has_dtmf ? 10 : has_enf ? 9 : has_lsb ? 8 :
        has_encoding || raw_tags ? 7 : has_comparisons ? 6 : has_discontinuities ? 5 : has_speech ? 4 : has_c2pa ? 3 : reproducible ? 2 : 1;
    Json root{{"schema_version", version}, {"title", document.title}, {"sources", Json::array()},
        {"annotations", Json::array()}, {"history", Json::array()}};
    for (const auto& source : document.sources) root["sources"].push_back(encode_source(source, reproducible, version >= 7));
    for (const auto& item : document.annotations) root["annotations"].push_back(encode_annotation(item));
    for (const auto& entry : document.history) {
        root["history"].push_back({{"timestamp_utc", entry.timestamp_utc}, {"source_sha256", entry.source_sha256},
            {"operation", entry.operation}, {"parameters", entry.parameters}});
    }
    if (version >= 2) { // Schema 2 and later always carry these arrays, even when byte-preserving tags alone raised the version.
        root["excerpts"] = Json::array();
        root["analyses"] = Json::array();
        for (const auto& excerpt : document.excerpts) root["excerpts"].push_back(encode_excerpt(excerpt));
        for (const auto& analysis : document.analyses) root["analyses"].push_back(encode_analysis(analysis));
    }
    if (version >= 3) {
        root["c2pa_verifications"] = Json::array();
        for (const auto& record : document.c2pa_verifications) root["c2pa_verifications"].push_back(encode_c2pa(record));
    }
    if (version >= 4) {
        root["speech_detections"] = Json::array();
        for (const auto& record : document.speech_detections) root["speech_detections"].push_back(encode_speech_detection(record));
    }
    if (version >= 5) {
        root["discontinuity_inspections"] = Json::array();
        for (const auto& record : document.discontinuity_inspections) {
            root["discontinuity_inspections"].push_back(encode_discontinuity_inspection(record));
        }
    }
    if (version >= 6) {
        root["comparisons"] = Json::array();
        for (const auto& record : document.comparisons) root["comparisons"].push_back(encode_comparison(record));
    }
    if (version >= 7) {
        root["encoding_inspections"] = Json::array();
        for (const auto& record : document.encoding_inspections) {
            root["encoding_inspections"].push_back(encode_encoding_inspection(record));
        }
    }
    if (version >= 8) {
        root["lsb_inspections"] = Json::array();
        for (const auto& record : document.lsb_inspections) root["lsb_inspections"].push_back(encode_lsb_inspection(record));
    }
    if (version >= 9) {
        root["enf_analyses"] = Json::array();
        for (const auto& record : document.enf_analyses) root["enf_analyses"].push_back(encode_enf_analysis(record));
    }
    if (version >= 10) {
        root["dtmf_analyses"] = Json::array();
        for (const auto& record : document.dtmf_analyses) root["dtmf_analyses"].push_back(encode_dtmf_analysis(record));
    }
    if (version >= 14) {
        root["filtered_excerpts"] = Json::array();
        for (const auto& record : document.filtered_excerpts) root["filtered_excerpts"].push_back(encode_filtered_excerpt(record));
    }
    if (version >= 15) {
        root["channel_stats"] = Json::array();
        for (const auto& record : document.channel_stats) root["channel_stats"].push_back(encode_channel_stats(record));
    }
    if (version >= 16) {
        const auto& info = document.information;
        root["information"] = {{"reference", info.reference}, {"examiner", info.examiner}, {"organization", info.organization},
            {"requester", info.requester}, {"received", info.received}, {"acquisition", info.acquisition},
            {"conclusions", info.conclusions}};
        root["report"] = {{"excluded_results", document.report.excluded_results},
            {"include_annotations", document.report.include_annotations}, {"include_history", document.report.include_history}};
    }
    if (version >= 17) {
        root["plugin_analyses"] = Json::array();
        for (const auto& record : document.plugin_analyses) root["plugin_analyses"].push_back(encode_plugin_analysis(record));
        root["processed_excerpts"] = Json::array();
        for (const auto& record : document.processed_excerpts) root["processed_excerpts"].push_back(encode_processed_excerpt(record));
    }
    try {
        return root.dump(2);
    } catch (const Json::exception& failure) {
        throw Error(ErrorCode::format, "Cannot serialize case document: " + std::string(failure.what()));
    }
}

CaseDocument parse_case(std::string_view text) {
    try {
        const auto root = Json::parse(text);
        const auto version = natural(root.at("schema_version"));
        if (version < 1 || version > 17) throw Error(ErrorCode::unsupported, "Unsupported case schema version");
        CaseDocument result;
        result.title = root.at("title").get<std::string>();
        for (const auto& source : root.at("sources").get_ref<const Json::array_t&>()) result.sources.push_back(decode_source(source));
        for (const auto& item : root.at("annotations").get_ref<const Json::array_t&>()) result.annotations.push_back(decode_annotation(item));
        for (const auto& entry : root.at("history").get_ref<const Json::array_t&>()) {
            result.history.push_back({entry.at("timestamp_utc").get<std::string>(), entry.at("source_sha256").get<std::string>(),
                entry.at("operation").get<std::string>(), entry.at("parameters").get<Tags>()});
        }
        if (version >= 2) {
            for (const auto& excerpt : root.at("excerpts").get_ref<const Json::array_t&>()) result.excerpts.push_back(decode_excerpt(excerpt));
            for (const auto& analysis : root.at("analyses").get_ref<const Json::array_t&>()) {
                result.analyses.push_back(decode_analysis(analysis, version));
            }
        }
        if (version >= 3) {
            for (const auto& record : root.at("c2pa_verifications").get_ref<const Json::array_t&>()) {
                result.c2pa_verifications.push_back(decode_c2pa(record));
            }
        }
        if (version >= 4) {
            for (const auto& record : root.at("speech_detections").get_ref<const Json::array_t&>()) {
                result.speech_detections.push_back(decode_speech_detection(record));
            }
        }
        if (version >= 5) {
            for (const auto& record : root.at("discontinuity_inspections").get_ref<const Json::array_t&>()) {
                result.discontinuity_inspections.push_back(decode_discontinuity_inspection(record));
            }
        }
        if (version >= 6) {
            for (const auto& record : root.at("comparisons").get_ref<const Json::array_t&>()) {
                result.comparisons.push_back(decode_comparison(record));
            }
        }
        if (version >= 7) {
            for (const auto& record : root.at("encoding_inspections").get_ref<const Json::array_t&>()) {
                result.encoding_inspections.push_back(decode_encoding_inspection(record));
            }
        }
        if (version >= 8) {
            for (const auto& record : root.at("lsb_inspections").get_ref<const Json::array_t&>()) {
                result.lsb_inspections.push_back(decode_lsb_inspection(record));
            }
        }
        if (version >= 9) {
            for (const auto& record : root.at("enf_analyses").get_ref<const Json::array_t&>()) {
                result.enf_analyses.push_back(decode_enf_analysis(record));
            }
        }
        if (version >= 10) {
            for (const auto& record : root.at("dtmf_analyses").get_ref<const Json::array_t&>()) {
                result.dtmf_analyses.push_back(decode_dtmf_analysis(record));
            }
        }
        if (version >= 14) {
            for (const auto& record : root.at("filtered_excerpts").get_ref<const Json::array_t&>()) {
                result.filtered_excerpts.push_back(decode_filtered_excerpt(record));
            }
        }
        if (version >= 15) {
            for (const auto& record : root.at("channel_stats").get_ref<const Json::array_t&>()) {
                result.channel_stats.push_back(decode_channel_stats(record));
            }
        }
        if (version >= 16) {
            const auto& info = root.at("information");
            result.information = {info.at("reference").get<std::string>(), info.at("examiner").get<std::string>(),
                info.at("organization").get<std::string>(), info.at("requester").get<std::string>(),
                info.at("received").get<std::string>(), info.at("acquisition").get<std::string>(),
                info.at("conclusions").get<std::string>()};
            const auto& report = root.at("report");
            result.report = {report.at("excluded_results").get<std::vector<std::string>>(),
                report.at("include_annotations").get<bool>(), report.at("include_history").get<bool>()};
        }
        if (version >= 17) {
            for (const auto& record : root.at("plugin_analyses").get_ref<const Json::array_t&>()) {
                result.plugin_analyses.push_back(decode_plugin_analysis(record));
            }
            for (const auto& record : root.at("processed_excerpts").get_ref<const Json::array_t&>()) {
                result.processed_excerpts.push_back(decode_processed_excerpt(record));
            }
        }
        detail::validate_case(result);
        return result;
    } catch (const Json::exception& failure) {
        throw Error(ErrorCode::format, "Invalid case JSON: " + std::string(failure.what()));
    } catch (const std::system_error& failure) {
        throw Error(ErrorCode::format, "Invalid path in case JSON: " + std::string(failure.what()));
    }
}

namespace {

constexpr std::string_view replay_json_format = "cy_audio_lab.case_replay";
constexpr std::uint64_t replay_json_version = 1;
constexpr std::array<std::string_view, 5> replay_file_kinds{"source", "excerpt", "filtered_excerpt", "c2pa_sidecar", "processed_excerpt"};
constexpr std::array<std::string_view, 4> replay_file_statuses{"verified", "missing", "mismatch", "unreadable"};
constexpr std::array<std::string_view, 5> replay_analysis_statuses{"matched", "mismatch", "blocked", "unavailable", "error"};
constexpr std::array<std::string_view, 2> replay_inputs{"source", "excerpt"};
constexpr std::array<std::string_view, 8> replay_error_codes{
    "invalid_argument", "io", "unsupported", "decode", "integrity", "network", "format", "cancelled"};

template<class Enum, std::size_t N>
std::string_view replay_enum_name(Enum value, const std::array<std::string_view, N>& names) {
    const auto index = static_cast<std::size_t>(value);
    if (index >= names.size()) throw Error(ErrorCode::format, "Invalid case replay enum value");
    return names[index];
}

template<class Enum, std::size_t N>
Enum decode_replay_enum(const Json& value, const std::array<std::string_view, N>& names) {
    const auto found = std::ranges::find(names, value.get_ref<const std::string&>());
    if (found == names.end()) throw Error(ErrorCode::format, "Unknown case replay enum value");
    return static_cast<Enum>(found - names.begin());
}

void validate_replay_report(const CaseReplayReport& replay) {
    for (const auto& file : replay.files) {
        if (file.id.empty() || file.path.empty() || !valid_digest(file.expected_sha256) ||
            (file.actual_sha256 && !valid_digest(*file.actual_sha256))) {
            throw Error(ErrorCode::format, "Invalid case replay file verification");
        }
    }
    for (const auto& analysis : replay.analyses) {
        if (analysis.id.empty() || analysis.analyzer.empty()) throw Error(ErrorCode::format, "Invalid case replay analysis");
        for (const auto& difference : analysis.differences) {
            if (difference.field.empty() || (difference.tolerance &&
                !(std::isfinite(*difference.tolerance) && *difference.tolerance >= 0))) {
                throw Error(ErrorCode::format, "Invalid case replay measurement difference");
            }
        }
    }
}

Json encode_replay_file(const CaseFileVerification& file) {
    return {{"kind", replay_enum_name(file.kind, replay_file_kinds)}, {"id", file.id},
        {"path", encode_evidence_text(utf8_path(file.path, true))}, {"expected_sha256", file.expected_sha256},
        {"actual_sha256", nullable(file.actual_sha256)}, {"status", replay_enum_name(file.status, replay_file_statuses)},
        {"detail", encode_evidence_text(file.detail)}};
}

CaseFileVerification decode_replay_file(const Json& file) {
    const auto path = decode_evidence_text(file.at("path"));
    const auto& actual = file.at("actual_sha256");
    return {decode_replay_enum<CaseFileKind>(file.at("kind"), replay_file_kinds), file.at("id").get<std::string>(),
        std::filesystem::path(std::u8string(path.begin(), path.end())), file.at("expected_sha256").get<std::string>(),
        actual.is_null() ? std::nullopt : std::optional{actual.get<std::string>()},
        decode_replay_enum<CaseFileStatus>(file.at("status"), replay_file_statuses), decode_evidence_text(file.at("detail"))};
}

Json encode_replay_analysis(const CaseAnalysisReplay& analysis) {
    Json differences = Json::array();
    for (const auto& difference : analysis.differences) {
        differences.push_back({{"field", difference.field}, {"recorded_value", encode_evidence_text(difference.recorded_value)},
            {"recalculated_value", encode_evidence_text(difference.recalculated_value)}, {"tolerance", nullable(difference.tolerance)}});
    }
    return {{"id", analysis.id}, {"analyzer", analysis.analyzer},
        {"input", analysis.input ? Json(replay_enum_name(*analysis.input, replay_inputs)) : Json(nullptr)},
        {"status", replay_enum_name(analysis.status, replay_analysis_statuses)},
        {"error", analysis.error ? Json(replay_enum_name(*analysis.error, replay_error_codes)) : Json(nullptr)},
        {"detail", encode_evidence_text(analysis.detail)}, {"differences", std::move(differences)}};
}

CaseAnalysisReplay decode_replay_analysis(const Json& analysis) {
    const auto& input = analysis.at("input");
    const auto& error = analysis.at("error");
    CaseAnalysisReplay result{analysis.at("id").get<std::string>(), analysis.at("analyzer").get<std::string>(),
        input.is_null() ? std::nullopt : std::optional{decode_replay_enum<ReplayInput>(input, replay_inputs)},
        decode_replay_enum<CaseReplayStatus>(analysis.at("status"), replay_analysis_statuses),
        error.is_null() ? std::nullopt : std::optional{decode_replay_enum<ErrorCode>(error, replay_error_codes)},
        decode_evidence_text(analysis.at("detail")), {}};
    for (const auto& difference : analysis.at("differences").get_ref<const Json::array_t&>()) {
        const auto& tolerance = difference.at("tolerance");
        result.differences.push_back({difference.at("field").get<std::string>(), decode_evidence_text(difference.at("recorded_value")),
            decode_evidence_text(difference.at("recalculated_value")), tolerance.is_null() ? std::nullopt : std::optional{tolerance.get<double>()}});
    }
    return result;
}

} // namespace

std::string serialize_case_replay(const CaseReplayReport& replay) {
    validate_replay_report(replay);
    try {
        Json root{{"format", replay_json_format}, {"schema_version", replay_json_version}, {"matches_recorded", replay.matches_recorded},
            {"files", Json::array()}, {"analyses", Json::array()}};
        for (const auto& file : replay.files) root["files"].push_back(encode_replay_file(file));
        for (const auto& analysis : replay.analyses) root["analyses"].push_back(encode_replay_analysis(analysis));
        return root.dump(2);
    } catch (const Json::exception& error) {
        throw Error(ErrorCode::format, "Cannot serialize case replay report: " + std::string(error.what()));
    }
}

CaseReplayReport parse_case_replay(std::string_view text) {
    try {
        const auto root = Json::parse(text);
        if (root.at("format").get_ref<const std::string&>() != replay_json_format) {
            throw Error(ErrorCode::format, "Expected a CyAudioLab case replay report");
        }
        if (natural(root.at("schema_version")) != replay_json_version) {
            throw Error(ErrorCode::unsupported, "Unsupported case replay schema version");
        }
        CaseReplayReport result;
        result.matches_recorded = root.at("matches_recorded").get<bool>();
        for (const auto& file : root.at("files").get_ref<const Json::array_t&>()) result.files.push_back(decode_replay_file(file));
        for (const auto& analysis : root.at("analyses").get_ref<const Json::array_t&>()) result.analyses.push_back(decode_replay_analysis(analysis));
        validate_replay_report(result);
        return result;
    } catch (const Json::exception& error) {
        throw Error(ErrorCode::format, "Invalid case replay JSON: " + std::string(error.what()));
    } catch (const std::system_error& error) {
        // Includes filesystem_error, and MSVC's error for a path that is not valid UTF-8.
        throw Error(ErrorCode::format, "Invalid path in case replay JSON: " + std::string(error.what()));
    }
}

namespace {

// The document as the report shows it: excluded results and optional sections removed.
CaseDocument reported_document(const CaseDocument& original, std::size_t& omitted) {
    CaseDocument document = original;
    const auto& excluded = original.report.excluded_results;
    omitted = 0;
    const auto drop = [&](auto& records) {
        omitted += std::erase_if(records, [&](const auto& record) { return std::ranges::find(excluded, record.id) != excluded.end(); });
    };
    drop(document.analyses);
    drop(document.channel_stats);
    drop(document.discontinuity_inspections);
    drop(document.comparisons);
    drop(document.encoding_inspections);
    drop(document.lsb_inspections);
    drop(document.enf_analyses);
    drop(document.dtmf_analyses);
    drop(document.c2pa_verifications);
    drop(document.speech_detections);
    drop(document.excerpts);
    drop(document.filtered_excerpts);
    drop(document.plugin_analyses);
    drop(document.processed_excerpts);
    if (!original.report.include_annotations) document.annotations.clear();
    if (!original.report.include_history) document.history.clear();
    return document;
}

void render_case_information(std::ostringstream& report, const CaseInformation& info) {
    if (info.empty()) return;
    const std::pair<const char*, const std::string*> fields[]{{"Case reference", &info.reference}, {"Examiner", &info.examiner},
        {"Organization", &info.organization}, {"Requested by", &info.requester}, {"Evidence received", &info.received},
        {"Acquisition", &info.acquisition}};
    bool any = false;
    for (const auto& [label, value] : fields) any |= !value->empty();
    if (any) {
        report << "<h2>Case information</h2><dl>";
        for (const auto& [label, value] : fields) {
            if (!value->empty()) report << "<dt>" << label << "</dt><dd><p>" << escape_html(*value) << "</p></dd>";
        }
        report << "</dl>";
    }
    if (!info.conclusions.empty()) report << "<h2>Conclusions</h2><p>" << escape_html(info.conclusions) << "</p>";
}

std::string plugin_time(std::uint64_t frame, int sample_rate) {
    if (sample_rate <= 0) return std::to_string(frame);
    const auto seconds = static_cast<double>(frame) / sample_rate;
    const auto minutes = static_cast<long long>(seconds / 60);
    char text[48];
    std::snprintf(text, sizeof text, "%lld:%06.3f", minutes, seconds - static_cast<double>(minutes) * 60);
    return text;
}

int plugin_sample_rate(const CaseDocument& document, const AnalysisSlice& slice) {
    const auto source = std::ranges::find(document.sources, slice.source_sha256, &SourceFile::sha256);
    if (source == document.sources.end()) return 0;
    const auto track = std::ranges::find(source->media.audio_tracks, slice.stream_index, &AudioTrack::stream_index);
    return track == source->media.audio_tracks.end() ? 0 : track->sample_rate;
}

void render_plugin_parameters(std::ostringstream& report, const PluginParameters& parameters) {
    report << "<p><small>Parameters: ";
    bool first = true;
    for (const auto& [id, value] : parameters.values) {
        report << (first ? "" : ", ") << "<code>" << escape_html(id) << "</code> = ";
        std::visit([&](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::string>) report << escape_html(item);
            else if constexpr (std::is_same_v<T, bool>) report << (item ? "on" : "off");
            else report << Json(item).dump();
        }, value);
        first = false;
    }
    if (first) report << "none";
    report << "</small></p>";
}

void render_plugin_sections(std::ostringstream& report, const CaseDocument& document) {
    if (!document.plugin_analyses.empty()) report << "<h2>Plugin analyses</h2>";
    for (const auto& record : document.plugin_analyses) {
        const auto rate = plugin_sample_rate(document, record.slice);
        const auto& result = record.result;
        report << "<section><h3>" << escape_html(record.plugin_label.empty() ? record.id : record.plugin_label + " · " + record.id)
            << "</h3><p><code>" << escape_html(record.plugin_id) << "</code> version "
            << escape_html(record.plugin_version) << (record.plugin_sha256 ? " &middot; external library " + *record.plugin_sha256 : std::string(" &middot; built-in"))
            << " &middot; CyAudioLab " << escape_html(record.analyzer.library_version) << " &middot; FFmpeg "
            << escape_html(record.analyzer.decoder_version) << "</p><p>Source <code>" << record.slice.source_sha256 << "</code>";
        if (record.slice.frames.end > record.slice.frames.begin) {
            report << " &middot; stream " << record.slice.stream_index << " &middot; " << plugin_time(record.slice.frames.begin, rate)
                << " to " << plugin_time(record.slice.frames.end, rate) << " (frames [" << record.slice.frames.begin << ", "
                << record.slice.frames.end << "))";
        } else {
            report << " &middot; file structure";
        }
        if (record.band) report << " &middot; band " << Json(record.band->low_hz).dump() << " to " << Json(record.band->high_hz).dump() << " Hz";
        if (!record.regions.empty()) report << " &middot; " << record.regions.size() << " spectrogram region(s)";
        if (record.reference) report << " &middot; reference <code>" << record.reference->source_sha256 << "</code>";
        report << "</p>";
        render_plugin_parameters(report, record.parameters);
        if (!result.summary.empty()) report << "<p><strong>" << escape_html(result.summary) << "</strong></p>";
        if (!result.metrics.empty()) {
            report << "<table class=\"report-table\"><thead><tr><th scope=\"col\">Measure</th><th scope=\"col\">Value</th></tr></thead><tbody>";
            for (const auto& metric : result.metrics) {
                report << "<tr><th scope=\"row\">" << escape_html(metric.label.empty() ? metric.id : metric.label) << "</th><td>"
                    << (std::isfinite(metric.value) ? Json(metric.value).dump() : std::string("n/a")) << " " << escape_html(metric.unit) << "</td></tr>";
            }
            report << "</tbody></table>";
        }
        if (!result.events.empty()) {
            report << "<p>" << result.events.size() << (result.events.size() == 1 ? " event" : " events")
                << "</p><table class=\"report-table\"><thead><tr><th scope=\"col\">Start</th><th scope=\"col\">End</th>"
                   "<th scope=\"col\">Event</th><th scope=\"col\">Score</th><th scope=\"col\">Detail</th></tr></thead><tbody>";
            for (std::size_t i = 0; i < result.events.size() && i < 200; ++i) {
                const auto& event = result.events[i];
                report << "<tr><td>" << plugin_time(event.frames.begin, rate) << "</td><td>" << plugin_time(event.frames.end, rate) << "</td><td>"
                    << escape_html(event.label.empty() ? event.kind : event.label);
                if (event.related) report << " (related " << plugin_time(event.related->begin, rate) << " to " << plugin_time(event.related->end, rate) << ")";
                report << "</td><td>" << (std::isfinite(event.score) ? Json(event.score).dump() : std::string("n/a")) << "</td><td>"
                    << escape_html(event.detail) << "</td></tr>";
            }
            report << "</tbody></table>";
            if (result.events.size() > 200) report << "<p><small>The case file lists all " << result.events.size() << " events.</small></p>";
        }
        for (const auto& table : result.tables) {
            report << "<details><summary>" << escape_html(table.label.empty() ? table.id : table.label)
                << "</summary><table class=\"report-table\"><thead><tr>";
            for (const auto& column : table.columns) report << "<th scope=\"col\">" << escape_html(column) << "</th>";
            report << "</tr></thead><tbody>";
            for (std::size_t row = 0; row < table.rows.size() && row < 500; ++row) {
                report << "<tr>";
                for (const auto& cell : table.rows[row]) report << "<td>" << escape_html(cell) << "</td>";
                report << "</tr>";
            }
            report << "</tbody></table></details>";
        }
        if (!result.series.empty()) {
            report << "<p><small>Curves recorded in the case file: ";
            for (std::size_t i = 0; i < result.series.size(); ++i) {
                report << (i ? ", " : "") << escape_html(result.series[i].label.empty() ? result.series[i].id : result.series[i].label)
                    << " (" << result.series[i].x.size() << " points)";
            }
            report << ".</small></p>";
        }
        for (const auto& note : result.notes) report << "<p><small>" << escape_html(note) << "</small></p>";
        report << "</section>";
    }
    if (!document.processed_excerpts.empty()) report << "<h2>Processed excerpts</h2>";
    for (const auto& record : document.processed_excerpts) {
        const auto rate = record.sample_rate;
        report << "<section><h3>" << escape_html(record.id) << "</h3><p><code>" << escape_html(utf8_path(record.relative_path, true))
            << "</code> &middot; SHA-256 <code>" << record.sha256 << "</code> &middot; " << record.byte_size << " bytes &middot; mono IEEE float, "
            << rate << " Hz</p><p>Source <code>" << record.slice.source_sha256 << "</code> &middot; stream " << record.slice.stream_index
            << " &middot; " << plugin_time(record.slice.frames.begin, rate) << " to " << plugin_time(record.slice.frames.end, rate)
            << "</p><p>Processing chain, in order:</p><ol>";
        for (const auto& step : record.chain) {
            report << "<li>" << escape_html(step.plugin_label) << " <code>" << escape_html(step.plugin_id) << "</code> version "
                << escape_html(step.plugin_version);
            if (step.band) report << ", band " << Json(step.band->low_hz).dump() << " to " << Json(step.band->high_hz).dump() << " Hz";
            if (!step.regions.empty()) report << ", " << step.regions.size() << " spectrogram region(s)";
            report << "</li>";
            render_plugin_parameters(report, step.parameters);
        }
        report << "</ol><p><small>A processed excerpt is a listening aid derived from the evidence. It is not the evidence.</small></p></section>";
    }
}

std::string render_case_html(const CaseDocument& original, const CaseReplayReport* replay) {
    detail::validate_case(original);
    std::size_t omitted = 0;
    const auto document = reported_document(original, omitted);
    std::ostringstream report;
    report.imbue(std::locale::classic());
    report << "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><title>" << escape_html(document.title)
        << "</title><style>body{max-width:78ch;margin:3rem auto;padding:0 1rem;font:16px system-ui}"
           "code,pre{overflow-wrap:anywhere}dd{margin-bottom:.75rem}p,pre{white-space:pre-wrap}"
           ".history-parameters code{white-space:pre-wrap}"
           ".report-table{border-collapse:collapse}.report-table th,.report-table td{padding:.25em .65em;border-bottom:1px solid #ccc;text-align:right}";
    if (replay) {
        report << ".replay-table{width:100%;table-layout:fixed}.replay-table th,.replay-table td{text-align:left;vertical-align:top;overflow-wrap:anywhere}"
            ".replay-table small{display:block;font-weight:normal}.replay-table td:last-child{white-space:pre-wrap}"
            ".replay-files>thead th:nth-child(2),.replay-analyses>thead th:nth-child(3){width:14%}.replay-files>thead th:nth-child(3){width:41%}"
            ".replay-analyses>thead th:nth-child(2){width:19%}.replay-differences code{white-space:pre-wrap}";
    }
    report << "</style><main><h1>" << escape_html(document.title) << "</h1>";
    render_case_information(report, document.information);
    const bool annotations = original.report.include_annotations;
    const bool history = original.report.include_history;
    if (omitted || !annotations || !history) {
        std::vector<std::string> parts;
        if (omitted) parts.push_back(std::to_string(omitted) + (omitted == 1 ? " recorded result" : " recorded results"));
        if (!annotations) parts.emplace_back("the annotations");
        if (!history) parts.emplace_back("the analysis history");
        report << "<p><small>This report omits ";
        for (std::size_t i = 0; i < parts.size(); ++i) report << (i ? (i + 1 == parts.size() ? " and " : ", ") : "") << parts[i];
        report << ". They remain in the case file" << (replay ? " and in the replay summary" : "") << ".</small></p>";
    }
    if (replay) render_replay_summary(report, *replay);
    report << "<h2>Source files</h2><dl>";
    for (const auto& source : document.sources) {
        report << "<dt>" << escape_html(utf8_path(source.path.filename())) << "</dt><dd><code>" << source.sha256
            << "</code><br>" << source.byte_size << " bytes &middot; " << escape_html(source.media.container);
        for (const auto& track : source.media.audio_tracks) {
            report << "<br>Stream " << track.stream_index << " &middot; " << escape_html(track.codec) << " &middot; "
                << track.sample_rate << " Hz &middot; " << track.channels << " channels";
        }
        report << "</dd>";
    }
    report << "</dl>";
    if (annotations) report << "<h2>Annotations</h2>";
    for (const auto& item : document.annotations) {
        const auto source = std::ranges::find(document.sources, item.source_sha256, &SourceFile::sha256);
        const auto& tracks = source->media.audio_tracks;
        const auto track = std::ranges::find(tracks, item.stream_index, &AudioTrack::stream_index);
        const bool point = item.frames.begin == item.frames.end;
        report << "<h3>" << escape_html(item.label) << "</h3><p>" << escape_html(item.note) << "</p><p>"
            << escape_html(utf8_path(source->path.filename())) << " &middot; stream " << item.stream_index << " &middot; ";
        render_channel_selection(report, item.channel);
        if (point) {
            report << " &middot; frame " << item.frames.begin;
        } else {
            report << " &middot; frames [" << item.frames.begin << ", " << item.frames.end << ")";
        }
        if (track->sample_rate > 0) {
            report << " (" << std::fixed << std::setprecision(3) << static_cast<double>(item.frames.begin) / track->sample_rate;
            if (!point) report << " &ndash; " << static_cast<double>(item.frames.end) / track->sample_rate;
            report << " s)" << std::defaultfloat << std::setprecision(6);
        }
        if (item.band) {
            report << " &middot; " << Json(item.band->low_hz).dump() << " &ndash; " << Json(item.band->high_hz).dump() << " Hz";
        }
        report << "</p>";
    }
    if (!document.history.empty()) report << "<h2>Analysis history</h2><ol>";
    for (const auto& entry : document.history) {
        report << "<li><h3>" << escape_html(entry.operation) << "</h3><dl><dt>Timestamp (UTC)</dt><dd>"
            << escape_html(entry.timestamp_utc) << "</dd>";
        if (!entry.source_sha256.empty()) report << "<dt>Source SHA-256</dt><dd><code>" << entry.source_sha256 << "</code></dd>";
        if (!entry.parameters.empty()) {
            report << "<dt>Parameters</dt><dd><dl class=\"history-parameters\">";
            for (const auto& [key, value] : entry.parameters) {
                report << "<dt><code>" << escape_html(key) << "</code></dt><dd><code>" << escape_html(value) << "</code></dd>";
            }
            report << "</dl></dd>";
        }
        report << "</dl></li>";
    }
    if (!document.history.empty()) report << "</ol>";
    if (!document.excerpts.empty()) report << "<h2>Extracted audio</h2><dl>";
    for (const auto& clip : document.excerpts) {
        report << "<dt>" << escape_html(clip.id) << " &middot; " << escape_html(utf8_path(clip.relative_path))
            << "</dt><dd>SHA-256 <code>" << clip.sha256 << "</code><br>Source <code>" << clip.slice.source_sha256
            << "</code> &middot; stream " << clip.slice.stream_index << " &middot; frames [" << clip.slice.frames.begin
            << ", " << clip.slice.frames.end << ") &middot; " << clip.sample_rate << " Hz &middot; " << clip.byte_size << " bytes<br>";
        render_channel_selection(report, clip.slice.channel, clip.derivation ? clip.derivation->source_channels : 0);
        if (clip.derivation) {
            const auto& version = clip.derivation->analyzer;
            report << "<br>WAV export revision " << version.revision << " &middot; CyAudioLab " << escape_html(version.library_version)
                << " &middot; FFmpeg " << escape_html(version.decoder_version);
        }
        report << "</dd>";
    }
    if (!document.excerpts.empty()) report << "</dl>";
    if (!document.filtered_excerpts.empty()) report << "<h2>Filtered listening</h2>";
    for (const auto& record : document.filtered_excerpts) {
        const auto url = relative_media_url(record.relative_path);
        const auto& version = record.analyzer;
        report << "<section><h3>" << escape_html(record.id) << "</h3><p>" << escape_html(version.id) << " revision "
            << version.revision << " &middot; CyAudioLab " << escape_html(version.library_version) << " &middot; FFmpeg "
            << escape_html(version.decoder_version) << "</p><p>Source <code>" << record.slice.source_sha256
            << "</code> &middot; stream " << record.slice.stream_index << " &middot; frames [" << record.slice.frames.begin
            << ", " << record.slice.frames.end << ")</p>";
        if (record.excerpt_id) report << "<p>Input excerpt " << escape_html(*record.excerpt_id) << "</p>";
        report << "<dl><dt>Band</dt><dd>" << Json(record.band.low_hz).dump() << " &ndash; " << Json(record.band.high_hz).dump()
            << " Hz</dd><dt>Channel selection</dt><dd>"
            << escape_html(encode_channel(record.slice.channel).dump()) << "</dd><dt>Filtered WAV (mono float32, " << record.sample_rate
            << " Hz)</dt><dd>" << escape_html(utf8_path(record.relative_path, true)) << "</dd><dt>WAV SHA-256</dt><dd><code>"
            << record.sha256 << "</code></dd></dl><audio controls preload=\"none\" src=\"" << url
            << "\" aria-label=\"Filtered excerpt\"></audio><p><a download href=\"" << url << "\">Download WAV</a></p></section>";
    }
    if (!document.analyses.empty()) report << "<h2>Reproducible measurements</h2>";
    for (const auto& analysis : document.analyses) {
        const auto& version = analysis.analyzer;
        report << "<section><h3>" << escape_html(analysis.id) << "</h3><p>" << escape_html(version.id) << " revision "
            << version.revision << " &middot; CyAudioLab " << escape_html(version.library_version) << " &middot; FFmpeg "
            << escape_html(version.decoder_version) << "</p><p>Source <code>" << analysis.slice.source_sha256
            << "</code> &middot; stream " << analysis.slice.stream_index << " &middot; frames [" << analysis.slice.frames.begin
            << ", " << analysis.slice.frames.end << ")</p>";
        if (analysis.excerpt_id) report << "<p>Excerpt " << escape_html(*analysis.excerpt_id) << "</p>";
        const auto* findings = std::get_if<std::vector<Finding>>(&analysis.measurements);
        report << "<details><summary>" << (findings ? "Channel and scan thresholds" : "Channel and settings") << "</summary><pre>"
            << escape_html(Json{{"channel", encode_channel(analysis.slice.channel)}, {"settings", encode_settings(analysis.settings)}}.dump(2))
            << "</pre></details>";
        if (findings) {
            report << "<details><summary>Anomaly findings (" << findings->size() << ")</summary>";
            render_scan_findings(report, *findings);
            report << "</details></section>";
            continue;
        }
        const auto* spectrum = std::get_if<Spectrum>(&analysis.measurements);
        const bool welch = spectrum && spectrum->scale == SpectralScale::power_density;
        report << "<details><summary>" << (welch ? "Welch power spectral density" : "Measurements") << "</summary>";
        if (welch) {
            report << "<p>Frequency spacing " << Json(spectrum->bin_width_hz).dump()
                << " Hz. Bins run from DC to Nyquist. Bin <var>k</var> is centered at <var>k</var> &times; the frequency spacing. "
                << "Values are in FS<sup>2</sup>/Hz (full scale squared per hertz).</p>";
        }
        report << "<pre>";
        if (spectrum && !welch) {
            report << escape_html(Json{{"bin_width_hz", spectrum->bin_width_hz}, {"bin_count", spectrum->bins.size()},
                {"scale", spectrum->scale}}.dump(2));
        } else if (const auto* stft = std::get_if<Spectrogram>(&analysis.measurements)) {
            report << escape_html(Json{{"bin_width_hz", stft->bin_width_hz}, {"bins_per_frame", stft->bins_per_frame},
                {"scale", stft->scale}, {"window_count", stft->window_start_frames.size()},
                {"first_window_start_frame", stft->window_start_frames.front()},
                {"last_window_start_frame", stft->window_start_frames.back()}}.dump(2));
        } else if (const auto* peaks = std::get_if<SpectralPeaksReport>(&analysis.measurements)) {
            auto fields = encode_measurements(analysis.measurements);
            fields["level_unit"] = peaks->scale == SpectralScale::amplitude ? "FS peak" : "FS^2/Hz";
            report << escape_html(fields.dump(2));
        } else {
            report << escape_html(encode_measurements(analysis.measurements).dump(2));
        }
        report << "</pre></details></section>";
    }
    if (!document.channel_stats.empty()) report << "<h2>Per-channel signal statistics</h2>";
    for (const auto& record : document.channel_stats) {
        const auto& version = record.analyzer;
        report << "<section><h3>" << escape_html(record.id) << "</h3><p>" << escape_html(version.id) << " revision "
            << version.revision << " &middot; CyAudioLab " << escape_html(version.library_version) << " &middot; FFmpeg "
            << escape_html(version.decoder_version) << "</p><p>Source <code>" << record.source_sha256
            << "</code> &middot; stream " << record.stream_index << " &middot; frames [" << record.frames.begin
            << ", " << record.frames.end << ")</p><p>Clipping threshold " << Json(record.settings.full_scale_threshold).dump()
            << " FS (absolute amplitude)</p><table class=\"report-table\"><thead><tr><th scope=\"col\">Channel index</th>"
            << "<th scope=\"col\">Peak (FS)</th><th scope=\"col\">RMS (FS)</th><th scope=\"col\">DC offset (FS)</th>"
            << "<th scope=\"col\">Samples at or above threshold</th></tr></thead><tbody>";
        for (std::size_t i = 0; i < record.channels.size(); ++i) {
            const auto& stats = record.channels[i];
            report << "<tr><th scope=\"row\">" << i << "</th><td>" << Json(stats.peak).dump() << "</td><td>"
                << Json(stats.rms).dump() << "</td><td>" << Json(stats.dc_offset).dump() << "</td><td>"
                << stats.full_scale_samples << "</td></tr>";
        }
        report << "</tbody></table></section>";
    }
    if (!document.discontinuity_inspections.empty()) report << "<h2>Discontinuity inspection</h2>";
    for (const auto& record : document.discontinuity_inspections) {
        const auto& version = record.analyzer;
        const auto& result = record.report;
        report << "<section><h3>" << escape_html(record.id) << "</h3><p>" << escape_html(version.id) << " revision "
            << version.revision << " &middot; CyAudioLab " << escape_html(version.library_version) << " &middot; FFmpeg "
            << escape_html(version.decoder_version) << "</p><p>Source <code>" << record.source_sha256 << "</code> &middot; stream "
            << result.source.track.stream_index << " &middot; " << result.source.frames_decoded << " decoded frames &middot; "
            << result.timestamp_comparisons << " timestamp comparisons &middot; " << result.events.size() << " events</p>"
            << "<details><summary>Decode settings and thresholds</summary><pre>"
            << escape_html(encode_discontinuity_options(record.options).dump(2)) << "</pre></details>"
            << "<details><summary>Timestamp and signal evidence by frame</summary><pre>"
            << escape_html(encode_discontinuity_report(result).dump(2)) << "</pre></details></section>";
    }
    if (!document.comparisons.empty()) report << "<h2>Recording comparison</h2>";
    for (const auto& record : document.comparisons) {
        const auto& version = record.analyzer;
        const auto& result = record.report;
        report << "<section><h3>" << escape_html(record.id) << "</h3><p>" << escape_html(version.id) << " revision "
            << version.revision << " &middot; CyAudioLab " << escape_html(version.library_version) << " &middot; FFmpeg "
            << escape_html(version.decoder_version) << "</p><dl><dt>Reference SHA-256</dt><dd><code>"
            << record.reference.source_sha256 << "</code> &middot; stream " << *record.reference.decode.stream_index
            << " &middot; " << record.reference.frames_decoded << " frames at " << result.reference_sample_rate
            << " Hz</dd><dt>Compared SHA-256</dt><dd><code>" << record.compared.source_sha256 << "</code> &middot; stream "
            << *record.compared.decode.stream_index << " &middot; " << record.compared.frames_decoded << " frames at "
            << result.compared_sample_rate << " Hz</dd></dl>";
        if (result.initial_offset_seconds) {
            report << "<p>Initial offset " << Json(*result.initial_offset_seconds).dump() << " s &middot; "
                << result.aligned.size() << " aligned spans &middot; " << result.changes.size() << " changes</p>";
        } else {
            report << "<p>Inconclusive alignment</p>";
        }
        report << "<details><summary>Comparison and decode settings</summary><pre>"
            << escape_html(Json{{"comparison", encode_comparison_options(record.options)},
                {"reference_decode", encode_decode_options(record.reference.decode)},
                {"compared_decode", encode_decode_options(record.compared.decode)}}.dump(2)) << "</pre></details>"
            << "<details><summary>Alignment and changes in native frames</summary><pre>"
            << escape_html(encode_comparison_report(result).dump(2)) << "</pre></details></section>";
    }
    if (!document.encoding_inspections.empty()) report << "<h2>Container and encoding inspection</h2>";
    for (const auto& record : document.encoding_inspections) {
        const auto& version = record.analyzer;
        report << "<section><h3>" << escape_html(record.id) << "</h3><p>" << escape_html(version.id) << " revision "
            << version.revision << " &middot; CyAudioLab " << escape_html(version.library_version) << " &middot; FFmpeg "
            << escape_html(version.decoder_version) << "</p><p>Examined source SHA-256 <code>" << record.source_sha256 << "</code></p>";
        if (record.reference_sha256) {
            report << "<p>Reference source SHA-256 <code>" << *record.reference_sha256 << "</code></p>";
        }
        if (const auto* wave = std::get_if<WaveContainerInspection>(&record.report)) {
            report << "<p>" << wave_container_names[static_cast<std::size_t>(wave->structure.container)] << " &middot; "
                << wave->structure.chunks.size() << " chunks &middot; " << wave->bext.size() << " BWF bext blocks</p>";
        } else if (const auto* mp3 = std::get_if<Mp3EncodingInspection>(&record.report)) {
            report << "<p>Bandwidth finding " << mp3_bandwidth_names[static_cast<std::size_t>(mp3->bandwidth_finding)];
            if (mp3->cutoff_hz) report << " &middot; cutoff " << Json(*mp3->cutoff_hz).dump() << " Hz";
            report << "</p>";
        } else {
            const auto& comparison = std::get<Mp3EncodingComparison>(record.report);
            report << "<p>MP3 relationship " << mp3_relationship_names[static_cast<std::size_t>(comparison.relationship)] << "</p>";
        }
        report << "<details><summary>Container and encoding evidence</summary><pre>"
            << escape_html(encode_encoding_report(record.report).dump(2)) << "</pre></details></section>";
    }
    if (!document.lsb_inspections.empty()) report << "<h2>Least-significant-bit inspection</h2>";
    for (const auto& record : document.lsb_inspections) {
        const auto& result = record.report;
        report << "<section><h3>" << escape_html(record.id) << "</h3><p>" << escape_html(record.analyzer.id) << " revision "
            << record.analyzer.revision << " &middot; CyAudioLab " << escape_html(record.analyzer.library_version)
            << "</p><p>Source SHA-256 <code>" << record.source_sha256 << "</code> &middot; PCM "
            << result.bits_per_sample << " valid bits &middot; frames [" << result.frames.begin << ", " << result.frames.end
            << ")</p><table class=\"report-table\"><thead><tr><th scope=\"col\">Channel index</th><th scope=\"col\">Zero bits</th>"
            << "<th scope=\"col\">One bits</th><th scope=\"col\">Transitions</th>"
            << "<th scope=\"col\">&chi;<sup>2</sup> balance</th></tr></thead><tbody>";
        for (std::size_t i = 0; i < result.channels.size(); ++i) {
            const auto& channel = result.channels[i];
            report << "<tr><th scope=\"row\">" << i << "</th><td>" << channel.zero_bits << "</td><td>" << channel.one_bits
                << "</td><td>" << channel.transitions << "</td><td>" << Json(channel.chi_square_balance).dump() << "</td></tr>";
        }
        report << "</tbody></table></section>";
    }
    if (!document.enf_analyses.empty()) report << "<h2>ENF analysis</h2>";
    for (const auto& record : document.enf_analyses) {
        const auto& version = record.analyzer;
        report << "<section><h3>" << escape_html(record.id) << "</h3><p>" << escape_html(version.id) << " revision "
            << version.revision << " &middot; CyAudioLab " << escape_html(version.library_version) << " &middot; FFmpeg "
            << escape_html(version.decoder_version) << "</p><p>Source <code>" << record.slice.source_sha256
            << "</code> &middot; stream " << record.slice.stream_index << " &middot; frames [" << record.slice.frames.begin
            << ", " << record.slice.frames.end << ")</p><p>Reference cadence " << Json(record.reference.cadence_seconds).dump()
            << " s &middot; " << record.reference.frequencies_hz.size() << " reference points</p>";
        if (const auto& match = record.report.match) {
            report << "<p>Reference offset " << match->reference_offset << " points &middot; " << match->matched_points
                << " matched points &middot; correlation " << Json(match->correlation).dump() << "</p>";
        } else {
            report << "<p>Inconclusive ENF comparison</p>";
        }
        report << "<details><summary>Channel and ENF settings</summary><pre>"
            << escape_html(Json{{"channel", encode_channel(record.slice.channel)}, {"settings", encode_enf_options(record.options)}}.dump(2))
            << "</pre></details><details><summary>ENF trace and reference comparison</summary><pre>"
            << escape_html(encode_enf_report(record.report).dump(2)) << "</pre></details></section>";
    }
    if (!document.dtmf_analyses.empty()) report << "<h2>DTMF detection</h2>";
    for (const auto& record : document.dtmf_analyses) {
        const auto& version = record.analyzer;
        report << "<section><h3>" << escape_html(record.id) << "</h3><p>" << escape_html(version.id) << " revision "
            << version.revision << " &middot; CyAudioLab " << escape_html(version.library_version) << " &middot; FFmpeg "
            << escape_html(version.decoder_version) << "</p><p>Source <code>" << record.slice.source_sha256
            << "</code> &middot; stream " << record.slice.stream_index << " &middot; frames [" << record.slice.frames.begin
            << ", " << record.slice.frames.end << ") &middot; " << record.report.sample_rate << " Hz &middot; "
            << record.report.window_frames << " frames per window &middot; " << record.report.events.size() << " detected symbols</p>"
            << "<details><summary>Channel and DTMF settings</summary><pre>"
            << escape_html(Json{{"channel", encode_channel(record.slice.channel)}, {"settings", encode_dtmf_options(record.options)}}.dump(2))
            << "</pre></details>";
        if (!record.report.events.empty()) {
            report << "<table class=\"report-table\"><thead><tr><th scope=\"col\">Symbol</th><th scope=\"col\">Start frame</th>"
                << "<th scope=\"col\">End frame (exclusive)</th><th scope=\"col\">Pair energy fraction</th></tr></thead><tbody>";
            for (const auto& event : record.report.events) {
                report << "<tr><th scope=\"row\">" << event.symbol << "</th><td>" << event.frames.begin << "</td><td>"
                    << event.frames.end << "</td><td>" << Json(event.pair_energy_fraction).dump() << "</td></tr>";
            }
            report << "</tbody></table>";
        }
        report << "</section>";
    }
    if (!document.speech_detections.empty()) report << "<h2>Synthetic speech detection</h2>";
    for (const auto& record : document.speech_detections) {
        const auto& version = record.analyzer;
        report << "<section><h3>" << escape_html(record.id) << "</h3><p>" << escape_html(version.id) << " revision "
            << version.revision << " &middot; CyAudioLab " << escape_html(version.library_version) << " &middot; FFmpeg "
            << escape_html(version.decoder_version) << " &middot; ONNX Runtime " << escape_html(record.onnx_runtime_version)
            << "</p><p>Source <code>" << record.slice.source_sha256 << "</code> &middot; stream " << record.slice.stream_index
            << " &middot; frames [" << record.slice.frames.begin << ", " << record.slice.frames.end << ")</p><dl>"
            << "<dt>Model</dt><dd>" << escape_html(record.model_id) << " &middot; " << escape_html(record.model_version)
            << "</dd><dt>Model SHA-256</dt><dd><code>" << record.model_sha256 << "</code></dd>"
            << "<dt>Lower threshold</dt><dd>" << Json(record.thresholds.lower).dump()
            << "</dd><dt>Higher threshold</dt><dd>" << Json(record.thresholds.higher).dump()
            << "</dd><dt>Score</dt><dd>" << (record.result.score ? Json(*record.result.score).dump() : "Unavailable")
            << "</dd><dt>Assessment</dt><dd>" << speech_assessment_name(record.result.assessment) << "</dd></dl>"
            << "<details><summary>Speech detection results</summary><pre>"
            << escape_html(encode_speech_result(record.result).dump(2)) << "</pre></details></section>";
    }
    if (!document.c2pa_verifications.empty()) report << "<h2>C2PA verification</h2>";
    for (const auto& record : document.c2pa_verifications) {
        report << "<section><h3>" << escape_html(record.id) << "</h3><dl><dt>Status</dt><dd>"
            << provenance_status_name(record.status) << "</dd><dt>Source SHA-256</dt><dd><code>"
            << record.source_sha256 << "</code></dd><dt>SDK</dt><dd>" << escape_html(record.sdk_version) << "</dd>";
        if (record.sidecar) {
            report << "<dt>Sidecar</dt><dd>" << escape_html(utf8_path(record.sidecar->relative_path, true))
                << "<br>SHA-256 <code>" << record.sidecar->sha256 << "</code></dd>";
        }
        if (record.active_manifest) report << "<dt>Active manifest</dt><dd>" << escape_html(*record.active_manifest) << "</dd>";
        if (record.signer) {
            const auto& cert = *record.signer;
            if (cert.common_name) report << "<dt>Signer</dt><dd>" << escape_html(*cert.common_name) << "</dd>";
            if (cert.issuer) report << "<dt>Issuer</dt><dd>" << escape_html(*cert.issuer) << "</dd>";
            if (cert.certificate_serial_number) {
                report << "<dt>Certificate serial number</dt><dd>" << escape_html(*cert.certificate_serial_number) << "</dd>";
            }
            if (cert.algorithm) report << "<dt>Signature algorithm</dt><dd>" << escape_html(*cert.algorithm) << "</dd>";
            if (cert.signing_time) report << "<dt>Signing time</dt><dd>" << escape_html(*cert.signing_time) << "</dd>";
        }
        report << "</dl></section>";
    }
    render_plugin_sections(report, document);
    report << "</main></html>";
    return report.str();
}

} // namespace

std::string render_html_report(const CaseDocument& document) {
    return render_case_html(document, nullptr);
}

std::string render_html_report(const CaseDocument& document, const CaseReplayReport& replay) {
    return render_case_html(document, &replay);
}

WaveStructure inspect_wave(const std::filesystem::path& path) {
    auto file = open_file(path);
    return read_riff(file, file_size(path, ErrorCode::io));
}

namespace {

std::vector<BwfMetadata> read_bwf(std::ifstream& file, const WaveStructure& wave) {
    std::vector<BwfMetadata> result;
    for (const auto& chunk : wave.chunks) {
        if (chunk.id != "bext") continue;
        constexpr std::size_t fixed_size = 602;
        if (chunk.size < fixed_size) throw Error(ErrorCode::format, "Truncated BWF bext chunk");
        file.seekg(static_cast<std::streamoff>(chunk.data_offset));
        std::array<std::uint8_t, fixed_size> buffer{};
        read_into(file, buffer);
        const auto bytes = std::span(buffer);
        const auto text = [&](std::size_t offset, std::size_t size) {
            const auto field = bytes.subspan(offset, size);
            auto end = std::ranges::find(field, 0);
            while (end != field.begin() && *(end - 1) == ' ') --end;
            return std::string(reinterpret_cast<const char*>(field.data()), static_cast<std::size_t>(end - field.begin()));
        };
        BwfMetadata metadata;
        metadata.chunk = chunk;
        metadata.version = static_cast<std::uint16_t>(little_endian(bytes.subspan(346, 2)));
        metadata.description = text(0, 256);
        metadata.originator = text(256, 32);
        metadata.originator_reference = text(288, 32);
        metadata.origination_date = text(320, 10);
        metadata.origination_time = text(330, 8);
        metadata.time_reference_samples = little_endian_64(bytes.subspan<338, 8>());
        std::size_t reserved = 348;
        if (metadata.version >= 1) {
            const auto id = bytes.subspan<348, 64>();
            if (std::ranges::any_of(id, [](auto byte) { return byte != 0; })) {
                metadata.umid.emplace();
                std::ranges::copy(id, metadata.umid->begin());
            }
            reserved = 412;
        }
        if (metadata.version >= 2) {
            const auto field = [&](std::size_t offset) -> std::optional<double> {
                const auto raw = static_cast<std::uint16_t>(little_endian(bytes.subspan(offset, 2)));
                if (raw == 0x7fff) return {};
                return static_cast<double>(std::bit_cast<std::int16_t>(raw)) / 100;
            };
            metadata.loudness = BwfLoudness{field(412), field(414), field(416), field(418), field(420)};
            reserved = 422;
        }
        metadata.reserved_bytes_nonzero = std::ranges::any_of(bytes.subspan(reserved), [](auto byte) { return byte != 0; });
        const auto history_size = chunk.size - fixed_size;
        if (history_size > metadata.coding_history.max_size()
            || history_size > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max())) {
            throw Error(ErrorCode::format, "BWF coding history size exceeds addressable memory");
        }
        metadata.coding_history.resize(static_cast<std::size_t>(history_size));
        if (history_size) {
            read_into(file, {reinterpret_cast<std::uint8_t*>(metadata.coding_history.data()), metadata.coding_history.size()});
            while (!metadata.coding_history.empty() && metadata.coding_history.back() == '\0') metadata.coding_history.pop_back();
        }
        result.push_back(std::move(metadata));
    }
    return result;
}

} // namespace

WaveContainerInspection detail::inspect_wave_container(const std::filesystem::path& path) {
    auto file = open_file(path);
    auto wave = read_riff(file, file_size(path, ErrorCode::io));
    auto bext = read_bwf(file, wave);
    return {std::move(wave), std::move(bext)};
}

std::vector<BwfMetadata> inspect_bwf(const std::filesystem::path& path) {
    return detail::inspect_wave_container(path).bext;
}

WaveLsbReport inspect_wave_lsb(const std::filesystem::path& path, std::optional<FrameRange> selection) {
    auto file = open_file(path);
    const auto wave = read_riff(file, file_size(path, ErrorCode::io));
    const auto format = std::ranges::find(wave.chunks, "fmt ", &RiffChunk::id);
    const auto data = std::ranges::find(wave.chunks, "data", &RiffChunk::id);
    if (format == wave.chunks.end() || data == wave.chunks.end() || format->size < 16) {
        throw Error(ErrorCode::format, "WAV requires format and data chunks");
    }
    file.seekg(static_cast<std::streamoff>(format->data_offset));
    std::array<std::uint8_t, 40> bytes{};
    read_into(file, std::span(bytes).first(static_cast<std::size_t>(std::min<std::uint64_t>(bytes.size(), format->size))));
    const auto field = [&](std::size_t offset) { return little_endian(std::span(bytes).subspan(offset, 2)); };
    const auto tag = field(0);
    const auto channels = field(2);
    const auto block_align = field(12);
    const auto container_bits = field(14);
    auto valid_bits = container_bits;
    if (tag == 0xfffe) {
        constexpr std::array<std::uint8_t, 16> pcm_guid{1, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
        if (format->size < 40 || field(16) < 22 || !std::ranges::equal(pcm_guid, std::span(bytes).subspan(24))) {
            throw Error(ErrorCode::unsupported, "LSB inspection requires integer PCM WAV");
        }
        valid_bits = field(18);
    } else if (tag != 1) {
        throw Error(ErrorCode::unsupported, "LSB inspection requires integer PCM WAV");
    }
    if (!channels || container_bits < 8 || container_bits > 32 || container_bits % 8 || !valid_bits
        || valid_bits > container_bits || block_align != channels * (container_bits / 8) || data->size % block_align) {
        throw Error(ErrorCode::format, "Invalid PCM WAV layout");
    }
    const auto end = data->size / block_align;
    const auto frames = selection.value_or(FrameRange{0, end});
    if (frames.begin > frames.end || frames.end > end) throw Error(ErrorCode::invalid_argument, "LSB selection outside input");
    WaveLsbReport result{valid_bits, frames, std::vector<LsbChannelStats>(channels)};
    std::vector<std::uint8_t> previous(channels);
    const auto batch = std::max<std::size_t>(1, 65536 / block_align);
    std::vector<std::uint8_t> buffer(batch * block_align);
    const auto bit_offset = container_bits - valid_bits;
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::frames, frames.end - frames.begin, batch);
    file.seekg(static_cast<std::streamoff>(data->data_offset + frames.begin * block_align));
    for (auto cursor = frames.begin; cursor < frames.end;) {
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(batch, frames.end - cursor));
        read_into(file, std::span(buffer).first(count * block_align));
        for (std::size_t i = 0; i < count; ++i) {
            for (std::size_t c = 0; c < channels; ++c) {
                const auto byte = buffer[i * block_align + c * (container_bits / 8) + bit_offset / 8];
                const auto bit = static_cast<std::uint8_t>((byte >> (bit_offset % 8)) & 1);
                auto& stats = result.channels[c];
                stats.one_bits += bit;
                stats.zero_bits += 1U - bit;
                if ((i || cursor != frames.begin) && bit != previous[c]) ++stats.transitions;
                previous[c] = bit;
            }
        }
        cursor += count;
        progress.update(cursor - frames.begin);
    }
    for (auto& stats : result.channels) {
        const auto difference = static_cast<double>(stats.one_bits) - static_cast<double>(stats.zero_bits);
        if (frames.end > frames.begin) stats.chi_square_balance = difference * difference / static_cast<double>(frames.end - frames.begin);
    }
    progress.finish(frames.end - frames.begin);
    return result;
}

ProvenanceResult inspect_provenance(const std::filesystem::path& path, const ProvenanceVerifier& verifier) {
    return verifier ? verifier(path) : verify_c2pa(path);
}

ProvenanceResult import_c2pa_validation_report(std::string_view verifier_json) {
    try {
        const auto root = Json::parse(verifier_json);
        if (!root.is_object()) throw Error(ErrorCode::format, "Expected a C2PA validation report object");
        const auto state = optional_field<std::string>(root, "validation_state");
        ProvenanceResult result;
        result.provider = "C2PA";
        result.manifest_json = verifier_json;
        result.active_manifest = optional_field<std::string>(root, "active_manifest");
        const Json* active = nullptr;
        if (const auto manifests = root.find("manifests"); result.active_manifest && !result.active_manifest->empty() &&
            manifests != root.end() && manifests->is_object()) {
            const auto manifest = manifests->find(*result.active_manifest);
            if (manifest != manifests->end() && manifest->is_object()) active = &*manifest;
        }
        if (!state) {
            result.diagnostics.emplace_back("C2PA report does not include a validation state");
        } else if (*state == "Invalid" || *state == "WellFormed") {
            result.status = ProvenanceStatus::invalid;
        } else if (*state == "Valid" || *state == "Trusted") {
            if (!active) {
                throw Error(ErrorCode::format, "C2PA report is missing its active manifest");
            }
            result.status = *state == "Trusted" ? ProvenanceStatus::valid_trusted : ProvenanceStatus::valid_untrusted;
        } else {
            result.diagnostics.emplace_back("Unknown C2PA validation state: " + *state);
        }
        if (active) {
            const auto signature = active->find("signature_info");
            if (signature != active->end() && signature->is_object()) {
                result.signer = decode_signer(*signature);
            }
        }
        const auto validation = root.find("validation_results");
        if (validation != root.end() && validation->is_object()) {
            const auto active_status = validation->find("activeManifest");
            if (active_status != validation->end() && active_status->is_object()) {
                for (const auto* type : {"failure", "informational"}) {
                    const auto codes = active_status->find(type);
                    if (codes == active_status->end() || !codes->is_array()) continue;
                    for (const auto& code : *codes) {
                        if (const auto value = optional_field<std::string>(code, "code")) result.diagnostics.push_back(*value);
                    }
                }
            }
        }
        return result;
    } catch (const Json::exception& failure) {
        throw Error(ErrorCode::format, "Invalid C2PA validation report: " + std::string(failure.what()));
    }
}

} // namespace cy::audio
