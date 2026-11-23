#include <cy_audio_lab/evidence.hpp>

#include "c2pa_verification.hpp"
#include "case_paths.hpp"
#include "case_validation.hpp"
#include "dtmf_options.hpp"
#include "encoding_reproduction.hpp"
#include "enf_options.hpp"
#include "model_scoring.hpp"
#include "operation_control.hpp"
#include "replay_measurements.hpp"
#include "sha256.hpp"
#include "signal_stats.hpp"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <random>
#include <set>
#include <type_traits>

namespace cy::audio {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] fs::path path_under(const fs::path& directory, const fs::path& relative) {
    if (!detail::is_case_relative_path(relative)) throw Error(ErrorCode::invalid_argument, "Expected a relative case file path");
    std::error_code error;
    auto root = fs::absolute(directory.empty() ? fs::path(".") : directory, error);
    if (!error) root = fs::weakly_canonical(root, error);
    if (error) throw Error(ErrorCode::io, "Cannot resolve case directory: " + error.message());
    const auto path = fs::weakly_canonical(root / relative, error);
    if (error) throw Error(ErrorCode::io, "Cannot resolve case file path: " + error.message());
    if (!detail::is_case_relative_path(path.lexically_relative(root))) {
        throw Error(ErrorCode::integrity, "File path exits its case directory");
    }
    return path;
}

bool same_file(const fs::path& first, const fs::path& second) {
    std::error_code error;
    if (fs::equivalent(first, second, error)) return true;
    const auto a = fs::weakly_canonical(first, error);
    if (error) return false;
    const auto b = fs::weakly_canonical(second, error);
    return !error && a == b;
}

void protect_case_files(const fs::path& output, const CaseDocument& document, const fs::path& directory) {
    for (const auto& source : document.sources) {
        if (same_file(output, directory / source.path)) throw Error(ErrorCode::integrity, "Output would overwrite a case source");
    }
    for (const auto& excerpt : document.excerpts) {
        if (same_file(output, path_under(directory, excerpt.relative_path))) {
            throw Error(ErrorCode::integrity, "Output would overwrite a recorded excerpt");
        }
    }
    for (const auto& excerpt : document.filtered_excerpts) {
        if (same_file(output, path_under(directory, excerpt.relative_path))) {
            throw Error(ErrorCode::integrity, "Output would overwrite a recorded filtered excerpt");
        }
    }
    for (const auto& excerpt : document.processed_excerpts) {
        if (same_file(output, path_under(directory, excerpt.relative_path))) {
            throw Error(ErrorCode::integrity, "Output would overwrite a recorded processed excerpt");
        }
    }
    for (const auto& verification : document.c2pa_verifications) {
        if (verification.sidecar && same_file(output, path_under(directory, verification.sidecar->relative_path))) {
            throw Error(ErrorCode::integrity, "Output would overwrite a recorded C2PA sidecar");
        }
    }
}

fs::path new_excerpt_destination(const CaseDocument& document, const fs::path& directory, const fs::path& relative_path) {
    auto target = path_under(directory, relative_path);
    protect_case_files(target, document, directory);
    std::error_code error;
    const bool exists = fs::exists(target, error);
    if (error) throw Error(ErrorCode::io, "Cannot inspect case excerpt destination: " + error.message());
    if (exists) throw Error(ErrorCode::integrity, "Case excerpt destination already exists");
    return target;
}

class StagedFile {
public:
    explicit StagedFile(const fs::path& target) {
        const auto parent = target.has_parent_path() ? target.parent_path() : fs::path(".");
        std::error_code error;
        fs::create_directories(parent, error);
        if (error) throw Error(ErrorCode::io, "Cannot create output directory: " + error.message());
        std::random_device random;
        for (int attempt = 0; attempt < 16; ++attempt) {
            auto candidate = parent / (".cy-audio-lab-" + std::to_string(random()) + "-" + std::to_string(random()));
            if (fs::create_directory(candidate, error)) {
                folder_ = std::move(candidate);
                return;
            }
            if (error && error != std::errc::file_exists) break;
        }
        throw Error(ErrorCode::io, "Cannot create a temporary case output directory");
    }

    StagedFile(const StagedFile&) = delete;
    StagedFile& operator=(const StagedFile&) = delete;
    ~StagedFile() {
        std::error_code error;
        fs::remove(path(), error);
        fs::remove(folder_, error);
    }

    [[nodiscard]] fs::path path() const { return folder_ / "output.part"; }

    void publish(const fs::path& target) const {
        std::error_code error;
        fs::rename(path(), target, error);
        if (error) throw Error(ErrorCode::io, "Cannot publish case output: " + error.message());
    }

    void publish_new(const fs::path& target) const {
        std::error_code error;
#ifdef _WIN32
        if (!MoveFileW(path().c_str(), target.c_str())) {
            error = {static_cast<int>(GetLastError()), std::system_category()};
        }
#else
        fs::create_hard_link(path(), target, error);
#endif
        if (error == std::errc::file_exists) throw Error(ErrorCode::integrity, "Case output destination already exists");
        if (error) throw Error(ErrorCode::io, "Cannot publish case output: " + error.message());
    }

private:
    fs::path folder_;
};

const CaseExcerpt& find_excerpt(const CaseDocument& document, std::string_view id) {
    const auto excerpt = std::ranges::find(document.excerpts, id, &CaseExcerpt::id);
    if (excerpt == document.excerpts.end()) throw Error(ErrorCode::invalid_argument, "Unknown case excerpt");
    return *excerpt;
}

const SourceFile& find_source(const CaseDocument& document, std::string_view sha256) {
    const auto source = std::ranges::find(document.sources, sha256, &SourceFile::sha256);
    if (source == document.sources.end()) throw Error(ErrorCode::invalid_argument, "Unknown case source");
    return *source;
}

fs::file_time_type verify_input_source(const SourceFile& source) {
    std::error_code error;
    const auto before = fs::last_write_time(source.path, error);
    if (error) throw Error(ErrorCode::io, "Cannot read case source modification time: " + error.message());
    if (!verify_source(source)) throw Error(ErrorCode::integrity, "Case source failed its size or SHA-256 check");
    return before;
}

void check_input_source_time(const fs::path& path, fs::file_time_type before) {
    std::error_code error;
    const auto after = fs::last_write_time(path, error);
    if (error || before != after) throw Error(ErrorCode::integrity, "Case source changed during analysis");
}

DecodeResult decode_case_range(const SourceFile& registered_source, const fs::path& directory, int stream_index,
    FrameRange frames, const auto& consume) {
    if (stream_index < 0 || frames.begin >= frames.end) {
        throw Error(ErrorCode::invalid_argument, "Case analysis requires a nonempty frame selection and a track");
    }
    auto source = registered_source;
    source.path = directory / source.path;
    const auto before = verify_input_source(source);
    const auto result = decode_blocks(source.path, [&](const AudioBlock& block) {
        const auto end = block.first_frame + block.audio.frame_count();
        if (end <= frames.begin) return true;
        const auto skip = static_cast<std::size_t>(std::max(block.first_frame, frames.begin) - block.first_frame);
        const auto offset = skip * static_cast<std::size_t>(block.audio.channels);
        consume(AudioView{block.audio.interleaved.subspan(offset), block.audio.sample_rate, block.audio.channels});
        return true;
    }, {stream_index, frames.end});
    if (result.frames_decoded != frames.end) throw Error(ErrorCode::invalid_argument, "Case selection extends beyond the decoded track");
    check_input_source_time(source.path, before);
    return result;
}

struct SelectedSource {
    AudioBuffer audio;
    int source_channels{};
};

SelectedSource read_source_selection(const CaseDocument& document, const fs::path& directory, const AnalysisSlice& slice) {
    AudioBuffer selected{{}, 0, 1};
    const auto& source = find_source(document, slice.source_sha256);
    const OperationControl block_control{detail::operation_stop_token(), {}};
    const auto result = decode_case_range(source, directory, slice.stream_index, slice.frames, [&](AudioView block) {
        const detail::OperationScope scope(block_control);
        const auto mono = select_audio(block, {{}, slice.channel});
        selected.interleaved.insert(selected.interleaved.end(), mono.interleaved.begin(), mono.interleaved.end());
    });
    selected.sample_rate = result.track.sample_rate;
    return {std::move(selected), result.track.channels};
}

AudioBuffer read_source(const CaseDocument& document, const fs::path& directory, const AnalysisSlice& slice) {
    return read_source_selection(document, directory, slice).audio;
}

std::vector<SignalStats> run_case_channel_stats(const SourceFile& source, const fs::path& directory, int stream_index,
    FrameRange frames, const StatsSettings& settings) {
    const auto threshold = settings.full_scale_threshold;
    if (!detail::valid_full_scale_threshold(threshold)) throw Error(ErrorCode::invalid_argument, "Invalid full-scale threshold");
    std::vector<detail::SignalStatsAccumulator> accumulators;
    decode_case_range(source, directory, stream_index, frames, [&](AudioView block) {
        const auto channels = static_cast<std::size_t>(block.channels);
        if (accumulators.empty()) accumulators.resize(channels);
        for (std::size_t offset = 0; offset < block.interleaved.size(); offset += channels) {
            for (std::size_t channel = 0; channel < channels; ++channel) {
                const auto sample = block.interleaved[offset + channel];
                if (!std::isfinite(sample)) throw Error(ErrorCode::format, "Non-finite audio sample");
                accumulators[channel].add(sample, threshold);
            }
        }
    });
    std::vector<SignalStats> result;
    result.reserve(accumulators.size());
    for (const auto& accumulator : accumulators) result.push_back(accumulator.finish());
    return result;
}

AudioBuffer read_excerpt(const fs::path& directory, const CaseExcerpt& excerpt, const AnalysisSlice& slice) {
    if (slice != excerpt.slice || slice.frames.begin >= slice.frames.end) {
        throw Error(ErrorCode::integrity, "Excerpt does not describe the analysis slice");
    }
    const auto path = path_under(directory, excerpt.relative_path);
    std::error_code error;
    const auto before = fs::last_write_time(path, error);
    if (error) throw Error(ErrorCode::io, "Cannot read case excerpt modification time: " + error.message());
    if (!verify_case_excerpt(directory, excerpt)) throw Error(ErrorCode::integrity, "Case excerpt failed its size or SHA-256 check");
    const auto frames = slice.frames.end - slice.frames.begin;
    const auto limit = frames < std::numeric_limits<std::uint64_t>::max() ? frames + 1 : frames;
    auto decoded = decode(path, {{}, limit});
    if (decoded.audio.channels != 1 || decoded.audio.sample_rate != excerpt.sample_rate || decoded.audio.view().frame_count() != frames
        || decoded.result.track.codec != "pcm_f32le") {
        throw Error(ErrorCode::integrity, "Case excerpt does not match the recorded PCM format or frame count");
    }
    const auto after = fs::last_write_time(path, error);
    if (error || before != after) throw Error(ErrorCode::integrity, "Case excerpt changed during replay");
    return std::move(decoded.audio);
}

AudioBuffer read_recording_input(const CaseDocument& document, const fs::path& directory, const AnalysisSlice& slice,
    const std::optional<std::string>& excerpt_id) {
    auto audio = read_source(document, directory, slice);
    if (excerpt_id) {
        const auto excerpt = read_excerpt(directory, find_excerpt(document, *excerpt_id), slice);
        if (audio.sample_rate != excerpt.sample_rate || audio.interleaved != excerpt.interleaved) {
            throw Error(ErrorCode::integrity, "Excerpt PCM differs from the verified source selection");
        }
    }
    return audio;
}

AudioBuffer read_replay_input(const CaseDocument& document, const fs::path& directory, const AnalysisSlice& slice,
    const std::optional<std::string>& excerpt_id, ReplayInput input) {
    if (input == ReplayInput::source) return read_source(document, directory, slice);
    if (input == ReplayInput::excerpt && excerpt_id) return read_excerpt(directory, find_excerpt(document, *excerpt_id), slice);
    throw Error(ErrorCode::invalid_argument, "The analysis has no linked excerpt for replay");
}

void write_le(const auto& write, std::uint32_t value, std::size_t size) {
    std::array<char, 4> bytes{};
    for (std::size_t i = 0; i < size; ++i) bytes[i] = static_cast<char>((value >> (i * 8)) & 0xff);
    write({bytes.data(), size});
}

void encode_excerpt(AudioView audio, const auto& write) {
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    constexpr auto limit = std::numeric_limits<std::uint32_t>::max();
    if (audio.frame_count() > (limit - 48U) / 4 || static_cast<std::uint64_t>(audio.sample_rate) * 4 > limit) {
        throw Error(ErrorCode::unsupported, "Selected excerpt is too large for an IEEE float RIFF/WAVE file");
    }
    const auto rate = static_cast<std::uint32_t>(audio.sample_rate);
    const auto frames = static_cast<std::uint32_t>(audio.frame_count());
    const auto bytes = frames * 4;
    const auto write_tag = [&](std::string_view tag) { write({tag.data(), tag.size()}); };
    write_tag("RIFF");
    write_le(write, 48 + bytes, 4);
    write_tag("WAVEfmt ");
    write_le(write, 16, 4);
    write_le(write, 3, 2); // WAVE_FORMAT_IEEE_FLOAT.
    write_le(write, 1, 2);
    write_le(write, rate, 4);
    write_le(write, rate * 4, 4);
    write_le(write, 4, 2);
    write_le(write, 32, 2);
    write_tag("fact");
    write_le(write, 4, 4);
    write_le(write, frames, 4);
    write_tag("data");
    write_le(write, bytes, 4);
    if constexpr (std::endian::native == std::endian::little) {
        auto remaining = std::span(reinterpret_cast<const char*>(audio.interleaved.data()), bytes);
        while (!remaining.empty()) {
            detail::check_operation_cancelled();
            const auto batch = remaining.first(std::min<std::size_t>(remaining.size(), 1024 * 1024));
            write(batch);
            remaining = remaining.subspan(batch.size());
        }
    } else {
        for (std::size_t i = 0; i < audio.interleaved.size(); ++i) {
            if (i % 16384 == 0) detail::check_operation_cancelled();
            write_le(write, std::bit_cast<std::uint32_t>(audio.interleaved[i]), 4);
        }
    }
}

void write_excerpt(const fs::path& path, AudioView audio) {
    std::ofstream output(path, std::ios::binary);
    encode_excerpt(audio, [&](std::span<const char> bytes) {
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    });
    output.close();
    if (!output) throw Error(ErrorCode::io, "Cannot write case excerpt");
}

struct ExcerptDigest {
    std::string sha256;
    std::uint64_t byte_size{};
};

ExcerptDigest digest_excerpt(AudioView audio) {
    detail::Sha256 digest;
    std::uint64_t size = 0;
    encode_excerpt(audio, [&](std::span<const char> bytes) {
        digest.update({reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
        size += bytes.size();
    });
    return {digest.finish(), size};
}

AnalyzerVersion current_excerpt_version() {
    return {"excerpt_export", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
}

AnalyzerVersion current_filtered_excerpt_version() {
    return {"filtered_excerpt", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
}

AnalyzerVersion current_channel_stats_version() {
    return {"channel_stats", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
}

AnalyzerVersion current_version(const ReplaySettings& settings) {
    if (std::holds_alternative<StatsSettings>(settings)) return {"signal_stats", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
    if (std::holds_alternative<FourierOptions>(settings)) return {"spectrum", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
    if (std::holds_alternative<SpectrogramSettings>(settings)) return {"spectrogram", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
    if (std::holds_alternative<WaveformSettings>(settings)) return {"waveform", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
    if (std::holds_alternative<SpectralPeaksSettings>(settings)) return {"spectral_peaks", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
    return {"scan", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
}

ReplayMeasurements run(AudioView input, const AnalysisSlice& slice, const ReplaySettings& settings) {
    if (const auto* config = std::get_if<StatsSettings>(&settings)) return measure(input, {}, config->full_scale_threshold);
    if (const auto* config = std::get_if<FourierOptions>(&settings)) return spectrum(input, *config);
    if (const auto* config = std::get_if<SpectrogramSettings>(&settings)) {
        auto result = spectrogram(input, config->fourier);
        for (auto& start : result.window_start_frames) start += slice.frames.begin;
        return result;
    }
    if (const auto* config = std::get_if<WaveformSettings>(&settings)) {
        auto points = waveform(input, config->max_points);
        for (auto& point : points) {
            point.frames.begin += slice.frames.begin;
            point.frames.end += slice.frames.begin;
        }
        return points;
    }
    if (const auto* config = std::get_if<SpectralPeaksSettings>(&settings)) {
        const auto result = spectrum(input, config->fourier);
        const auto band = config->band.value_or(FrequencyBand{0, input.sample_rate / 2.0});
        return SpectralPeaksReport{band, result.bin_width_hz, result.scale, spectral_peaks(result, config->max_peaks, band)};
    }
    auto findings = scan(input, std::get<ScanOptions>(settings));
    for (auto& item : findings) {
        item.frames.begin += slice.frames.begin;
        item.frames.end += slice.frames.begin;
    }
    return findings;
}

using detail::MeasurementComparison;
using detail::MeasurementDifferences;

void compare_frames(MeasurementComparison& comparison, const FrameRange& a, const FrameRange& b) {
    comparison.exact("begin", a.begin, b.begin);
    comparison.exact("end", a.end, b.end);
}

void compare_band(MeasurementComparison& comparison, const FrequencyBand& a, const FrequencyBand& b) {
    comparison.approximate("low_hz", a.low_hz, b.low_hz);
    comparison.approximate("high_hz", a.high_hz, b.high_hz);
}

void compare_signal_stats(MeasurementComparison& comparison, const SignalStats& a, const SignalStats& b) {
    comparison.exact("frames", a.frames, b.frames);
    comparison.exact("full_scale_samples", a.full_scale_samples, b.full_scale_samples);
    comparison.approximate("peak", a.peak, b.peak);
    comparison.approximate("rms", a.rms, b.rms);
    comparison.approximate("dc_offset", a.dc_offset, b.dc_offset);
}

void compare_measurements(MeasurementComparison& comparison, const ReplayMeasurements& original, const ReplayMeasurements& replayed) {
    if (original.index() != replayed.index()) {
        comparison.exact("measurement_type", original.index(), replayed.index());
        return;
    }
    if (const auto* a = std::get_if<SignalStats>(&original)) {
        compare_signal_stats(comparison, *a, std::get<SignalStats>(replayed));
        return;
    }
    if (const auto* a = std::get_if<Spectrum>(&original)) {
        const auto& b = std::get<Spectrum>(replayed);
        comparison.exact("scale", a->scale, b.scale);
        comparison.approximate("bin_width_hz", a->bin_width_hz, b.bin_width_hz);
        comparison.numbers("bins", a->bins, b.bins);
        return;
    }
    if (const auto* a = std::get_if<Spectrogram>(&original)) {
        const auto& b = std::get<Spectrogram>(replayed);
        comparison.exact("settings.window_size", a->settings.window_size, b.settings.window_size);
        comparison.exact("settings.hop_size", a->settings.hop_size, b.settings.hop_size);
        comparison.exact("settings.window", a->settings.window, b.settings.window);
        comparison.exact("settings.scale", a->settings.scale, b.settings.scale);
        comparison.exact("scale", a->scale, b.scale);
        comparison.exact("bins_per_frame", a->bins_per_frame, b.bins_per_frame);
        comparison.approximate("bin_width_hz", a->bin_width_hz, b.bin_width_hz);
        comparison.sequence("window_start_frames", a->window_start_frames, b.window_start_frames,
            [](MeasurementComparison& item, std::uint64_t first, std::uint64_t second) { item.exact({}, first, second); });
        comparison.numbers("bins", a->bins, b.bins);
        return;
    }
    if (const auto* a = std::get_if<std::vector<WaveformPoint>>(&original)) {
        comparison.sequence("points", *a, std::get<std::vector<WaveformPoint>>(replayed),
            [](MeasurementComparison& item, const WaveformPoint& first, const WaveformPoint& second) {
                item.section("frames", [&] { compare_frames(item, first.frames, second.frames); });
                item.approximate("min", first.min, second.min);
                item.approximate("max", first.max, second.max);
                item.approximate("rms", first.rms, second.rms);
            });
        return;
    }
    if (const auto* a = std::get_if<SpectralPeaksReport>(&original)) {
        const auto& b = std::get<SpectralPeaksReport>(replayed);
        comparison.exact("scale", a->scale, b.scale);
        comparison.approximate("bin_width_hz", a->bin_width_hz, b.bin_width_hz);
        comparison.section("band", [&] { compare_band(comparison, a->band, b.band); });
        comparison.sequence("peaks", a->peaks, b.peaks, [](MeasurementComparison& item, const SpectralPeak& first, const SpectralPeak& second) {
            item.approximate("frequency_hz", first.frequency_hz, second.frequency_hz);
            item.approximate("value", first.value, second.value);
        });
        return;
    }
    comparison.sequence("findings", std::get<std::vector<Finding>>(original), std::get<std::vector<Finding>>(replayed),
        [](MeasurementComparison& item, const Finding& a, const Finding& b) {
            item.exact("kind", a.kind, b.kind);
            item.section("frames", [&] { compare_frames(item, a.frames, b.frames); });
            item.approximate("measurement", a.measurement, b.measurement);
            item.optional("band", a.band, b.band, compare_band);
        });
}

AnalyzerVersion current_speech_version() {
    return {"synthetic_speech", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
}

ModelAnalysis run_case_speech(const ModelStore& store, AudioView audio, const AnalysisSlice& slice,
    SpeechDetectionThresholds thresholds, bool allow_download, const DownloadProgress& progress, std::stop_token stop) {
    auto analysis = detect_synthetic_speech(store, audio, {{}, allow_download, thresholds}, progress, stop);
    analysis.frames = slice.frames;
    analysis.channel = slice.channel;
    for (auto& segment : analysis.result.segments) {
        segment.frames.begin += slice.frames.begin;
        segment.frames.end += slice.frames.begin;
    }
    return analysis;
}

void compare_speech_result(MeasurementComparison& comparison, const ModelResult& saved, const ModelResult& actual) {
    comparison.exact("assessment", saved.assessment, actual.assessment);
    comparison.approximate("score", saved.score, actual.score, 1e-5, 0);
    comparison.sequence("segments", saved.segments, actual.segments, [](MeasurementComparison& item, const ScoredSegment& a, const ScoredSegment& b) {
        item.section("frames", [&] { compare_frames(item, a.frames, b.frames); });
        item.approximate("score", a.score, b.score, 1e-5, 0);
    });
}

AnalyzerVersion current_discontinuity_version() {
    return {"discontinuities", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
}

DiscontinuityReport run_case_discontinuities(SourceFile source, const fs::path& directory,
    const DiscontinuityOptions& options) {
    source.path = directory / source.path;
    const auto before = verify_input_source(source);
    auto report = inspect_discontinuities(source.path, options);
    check_input_source_time(source.path, before);
    return report;
}

void compare_discontinuity(MeasurementComparison& comparison, const Discontinuity& saved, const Discontinuity& actual) {
    comparison.exact("frame", saved.frame, actual.frame);
    comparison.optional("timestamp", saved.timestamp, actual.timestamp,
        [](MeasurementComparison& item, const TimestampDiscontinuity& a, const TimestampDiscontinuity& b) {
            item.approximate("expected_seconds", a.expected_seconds, b.expected_seconds);
            item.approximate("observed_seconds", a.observed_seconds, b.observed_seconds);
            item.approximate("delta_seconds", a.delta_seconds, b.delta_seconds);
        });
    comparison.optional("signal", saved.signal, actual.signal,
        [](MeasurementComparison& item, const SignalDiscontinuity& a, const SignalDiscontinuity& b) {
            item.exact("estimated_frame", a.estimated_frame, b.estimated_frame);
            item.section("context", [&] { compare_frames(item, a.context, b.context); });
            item.sequence("changes", a.changes, b.changes, [](MeasurementComparison& change, const SignalChange& first, const SignalChange& second) {
                change.exact("kind", first.kind, second.kind);
                change.exact("channel", first.channel, second.channel);
                change.exact("other_channel", first.other_channel, second.other_channel);
                change.approximate("before", first.before, second.before);
                change.approximate("after", first.after, second.after);
            });
        });
}

void compare_discontinuity_report(MeasurementComparison& comparison, const DiscontinuityReport& saved, const DiscontinuityReport& actual) {
    const auto& a = saved.source.track;
    const auto& b = actual.source.track;
    comparison.exact("source.track.stream_index", a.stream_index, b.stream_index);
    comparison.exact("source.track.sample_rate", a.sample_rate, b.sample_rate);
    comparison.exact("source.track.channels", a.channels, b.channels);
    comparison.exact("source.track.channel_layout", a.channel_layout, b.channel_layout);
    comparison.exact("source.track.codec", a.codec, b.codec);
    comparison.exact("source.end", saved.source.end, actual.source.end);
    comparison.exact("source.frames_decoded", saved.source.frames_decoded, actual.source.frames_decoded);
    comparison.exact("decoded_blocks", saved.decoded_blocks, actual.decoded_blocks);
    comparison.exact("timestamped_blocks", saved.timestamped_blocks, actual.timestamped_blocks);
    comparison.exact("timestamp_comparisons", saved.timestamp_comparisons, actual.timestamp_comparisons);
    comparison.sequence("events", saved.events, actual.events, compare_discontinuity);
}

AnalyzerVersion current_comparison_version() {
    return {"recording_comparison", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
}

DecodedAudio decode_comparison_input(SourceFile source, const fs::path& directory, const DecodeOptions& options) {
    source.path = directory / source.path;
    const auto before = verify_input_source(source);
    auto decoded = decode(source.path, options);
    check_input_source_time(source.path, before);
    return decoded;
}

struct ComparisonRun {
    CaseComparisonInput reference;
    CaseComparisonInput compared;
    ComparisonReport report;
};

ComparisonRun run_case_comparison(const fs::path& directory, const SourceFile& reference, const SourceFile& compared,
    const ComparisonOptions& options, const DecodeOptions& reference_decode, const DecodeOptions& compared_decode) {
    const auto first = decode_comparison_input(reference, directory, reference_decode);
    const auto second = decode_comparison_input(compared, directory, compared_decode);
    return {{reference.sha256, {first.result.track.stream_index, reference_decode.max_frames}, first.result.frames_decoded},
        {compared.sha256, {second.result.track.stream_index, compared_decode.max_frames}, second.result.frames_decoded},
        compare_recordings(first.audio.view(), second.audio.view(), options)};
}

void compare_comparison_report(MeasurementComparison& comparison, const ComparisonReport& saved, const ComparisonReport& actual) {
    comparison.exact("reference_sample_rate", saved.reference_sample_rate, actual.reference_sample_rate);
    comparison.exact("compared_sample_rate", saved.compared_sample_rate, actual.compared_sample_rate);
    comparison.approximate("initial_offset_seconds", saved.initial_offset_seconds, actual.initial_offset_seconds);
    comparison.sequence("aligned", saved.aligned, actual.aligned, [](MeasurementComparison& item, const AlignedAudioSpan& a, const AlignedAudioSpan& b) {
        item.section("reference", [&] { compare_frames(item, a.reference, b.reference); });
        item.section("compared", [&] { compare_frames(item, a.compared, b.compared); });
        item.approximate("correlation", a.correlation, b.correlation);
    });
    comparison.sequence("changes", saved.changes, actual.changes, [](MeasurementComparison& item, const ComparisonChange& a, const ComparisonChange& b) {
        item.exact("kind", a.kind, b.kind);
        item.optional("reference", a.reference, b.reference, compare_frames);
        item.optional("compared", a.compared, b.compared, compare_frames);
        item.approximate("correlation", a.correlation, b.correlation);
    });
}

using detail::EncodingInspector;

AnalyzerVersion current_encoding_version(EncodingInspector inspector) {
    return {std::string(detail::encoding_analyzer_ids[static_cast<std::size_t>(inspector)]), 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
}

EncodingInspectionReport run_case_encoding(const CaseDocument& document, const fs::path& directory,
    std::string_view source_sha256, std::optional<std::string_view> reference_sha256, EncodingInspector inspector) {
    if (reference_sha256.has_value() != (inspector == EncodingInspector::mp3_comparison)) {
        throw Error(ErrorCode::invalid_argument, "An MP3 encoding comparison requires a reference source");
    }
    auto source = find_source(document, source_sha256);
    source.path = directory / source.path;
    const auto before = verify_input_source(source);
    EncodingInspectionReport report;
    if (reference_sha256) {
        auto reference = find_source(document, *reference_sha256);
        reference.path = directory / reference.path;
        const auto reference_before = verify_input_source(reference);
        report = compare_mp3_encodings(reference.path, source.path);
        check_input_source_time(reference.path, reference_before);
    } else if (inspector == EncodingInspector::wave) {
        report = detail::inspect_wave_container(source.path);
    } else {
        report = inspect_mp3_encoding(source.path);
    }
    check_input_source_time(source.path, before);
    return report;
}

RecordedEncodingInspection record_case_encoding(const CaseDocument& document, const fs::path& directory,
    std::string_view source_sha256, std::optional<std::string_view> reference_sha256, std::string id, EncodingInspector inspector) {
    if (id.empty() || std::ranges::find(document.encoding_inspections, id, &RecordedEncodingInspection::id) !=
        document.encoding_inspections.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate encoding inspection id");
    }
    auto report = run_case_encoding(document, directory, source_sha256, reference_sha256, inspector);
    std::optional<std::string> reference;
    if (reference_sha256) reference.emplace(*reference_sha256);
    return {std::move(id), std::string(source_sha256), std::move(reference), current_encoding_version(inspector), std::move(report)};
}

void compare_riff_chunk(MeasurementComparison& item, const RiffChunk& a, const RiffChunk& b) {
    item.exact("id", a.id, b.id);
    item.exact("data_offset", a.data_offset, b.data_offset);
    item.exact("size", a.size, b.size);
}

void compare_bext(MeasurementComparison& item, const BwfMetadata& a, const BwfMetadata& b) {
    item.section("chunk", [&] { compare_riff_chunk(item, a.chunk, b.chunk); });
    item.exact("version", a.version, b.version);
    item.exact("description", a.description, b.description);
    item.exact("originator", a.originator, b.originator);
    item.exact("originator_reference", a.originator_reference, b.originator_reference);
    item.exact("origination_date", a.origination_date, b.origination_date);
    item.exact("origination_time", a.origination_time, b.origination_time);
    item.exact("time_reference_samples", a.time_reference_samples, b.time_reference_samples);
    item.optional("umid", a.umid, b.umid, [](MeasurementComparison& field, const auto& first, const auto& second) {
        field.sequence("bytes", first, second,
            [](MeasurementComparison& byte, std::uint8_t left, std::uint8_t right) { byte.exact({}, left, right); });
    });
    item.optional("loudness", a.loudness, b.loudness, [](MeasurementComparison& field, const BwfLoudness& first, const BwfLoudness& second) {
        field.exact("integrated_lufs", first.integrated_lufs, second.integrated_lufs);
        field.exact("range_lu", first.range_lu, second.range_lu);
        field.exact("max_true_peak_dbtp", first.max_true_peak_dbtp, second.max_true_peak_dbtp);
        field.exact("max_momentary_lufs", first.max_momentary_lufs, second.max_momentary_lufs);
        field.exact("max_short_term_lufs", first.max_short_term_lufs, second.max_short_term_lufs);
    });
    item.exact("coding_history", a.coding_history, b.coding_history);
    item.exact("reserved_bytes_nonzero", a.reserved_bytes_nonzero, b.reserved_bytes_nonzero);
}

void compare_mp3_stream(MeasurementComparison& item, const Mp3StreamProfile& a, const Mp3StreamProfile& b) {
    item.exact("version", a.version, b.version);
    item.exact("sample_rate", a.sample_rate, b.sample_rate);
    item.exact("channels", a.channels, b.channels);
    item.exact("audio_frames", a.audio_frames, b.audio_frames);
    item.exact("first_audio_offset", a.first_audio_offset, b.first_audio_offset);
    item.exact("audio_end_offset", a.audio_end_offset, b.audio_end_offset);
    item.exact("id3v2_bytes", a.id3v2_bytes, b.id3v2_bytes);
    item.exact("has_id3v1", a.has_id3v1, b.has_id3v1);
    item.exact("unparsed_prefix_bytes", a.unparsed_prefix_bytes, b.unparsed_prefix_bytes);
    item.exact("unparsed_suffix_bytes", a.unparsed_suffix_bytes, b.unparsed_suffix_bytes);
    item.exact("seek_header", a.seek_header, b.seek_header);
    item.exact("mpeg_audio_sha256", a.mpeg_audio_sha256, b.mpeg_audio_sha256);
    if (a.bitrate_histogram_kbps != b.bitrate_histogram_kbps) {
        item.section("bitrate_histogram_kbps", [&] {
            for (const auto& [rate, count] : a.bitrate_histogram_kbps) {
                const auto found = b.bitrate_histogram_kbps.find(rate);
                const auto current = found == b.bitrate_histogram_kbps.end() ? std::nullopt : std::optional{found->second};
                item.exact(std::to_string(rate), std::optional{count}, current);
            }
            for (const auto& [rate, count] : b.bitrate_histogram_kbps) {
                if (!a.bitrate_histogram_kbps.contains(rate)) item.exact(std::to_string(rate), std::optional<std::uint64_t>{}, std::optional{count});
            }
        });
    }
}

void compare_encoding_report(MeasurementComparison& comparison, const EncodingInspectionReport& saved, const EncodingInspectionReport& actual) {
    if (saved.index() != actual.index()) {
        comparison.exact("inspection_type", saved.index(), actual.index());
        return;
    }
    if (const auto* wave = std::get_if<WaveContainerInspection>(&saved)) {
        const auto& current = std::get<WaveContainerInspection>(actual);
        comparison.exact("structure.container", wave->structure.container, current.structure.container);
        comparison.exact("structure.declared_file_size", wave->structure.declared_file_size, current.structure.declared_file_size);
        comparison.exact("structure.trailing_bytes", wave->structure.trailing_bytes, current.structure.trailing_bytes);
        comparison.sequence("structure.chunks", wave->structure.chunks, current.structure.chunks, compare_riff_chunk);
        comparison.sequence("bext", wave->bext, current.bext, compare_bext);
        return;
    }
    if (const auto* mp3 = std::get_if<Mp3EncodingInspection>(&saved)) {
        const auto& current = std::get<Mp3EncodingInspection>(actual);
        comparison.section("stream", [&] { compare_mp3_stream(comparison, mp3->stream, current.stream); });
        comparison.exact("bandwidth_finding", mp3->bandwidth_finding, current.bandwidth_finding);
        comparison.approximate("cutoff_hz", mp3->cutoff_hz, current.cutoff_hz);
        comparison.approximate("cutoff_drop_db", mp3->cutoff_drop_db, current.cutoff_drop_db);
        comparison.exact("spectral_frames", mp3->spectral_frames, current.spectral_frames);
        comparison.exact("spectral_error", mp3->spectral_error, current.spectral_error);
        return;
    }
    const auto& a = std::get<Mp3EncodingComparison>(saved);
    const auto& b = std::get<Mp3EncodingComparison>(actual);
    comparison.section("reference", [&] { compare_mp3_stream(comparison, a.reference, b.reference); });
    comparison.section("examined", [&] { compare_mp3_stream(comparison, a.examined, b.examined); });
    comparison.exact("relationship", a.relationship, b.relationship);
    comparison.approximate("reference_coverage", a.reference_coverage, b.reference_coverage);
    comparison.approximate("examined_coverage", a.examined_coverage, b.examined_coverage);
}

AnalyzerVersion current_lsb_version() {
    return {"wave_lsb", 1, CYAUDIOLAB_VERSION, {}};
}

WaveLsbReport run_case_lsb(SourceFile source, const fs::path& directory, std::optional<FrameRange> frames) {
    source.path = directory / source.path;
    const auto before = verify_input_source(source);
    auto report = inspect_wave_lsb(source.path, frames);
    check_input_source_time(source.path, before);
    return report;
}

void compare_lsb_report(MeasurementComparison& comparison, const WaveLsbReport& saved, const WaveLsbReport& actual) {
    comparison.exact("bits_per_sample", saved.bits_per_sample, actual.bits_per_sample);
    comparison.section("frames", [&] { compare_frames(comparison, saved.frames, actual.frames); });
    comparison.sequence("channels", saved.channels, actual.channels, [](MeasurementComparison& item, const LsbChannelStats& a, const LsbChannelStats& b) {
        item.exact("zero_bits", a.zero_bits, b.zero_bits);
        item.exact("one_bits", a.one_bits, b.one_bits);
        item.exact("transitions", a.transitions, b.transitions);
        item.approximate("chi_square_balance", a.chi_square_balance, b.chi_square_balance);
    });
}

AnalyzerVersion current_enf_version() {
    return {"enf", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
}

EnfAnalysisReport run_case_enf(AudioView audio, const AnalysisSlice& slice, const EnfReference& reference, const CaseEnfOptions& options) {
    const auto grid = detail::enf_grid(options.trace, audio.sample_rate);
    if (!grid) throw Error(ErrorCode::invalid_argument, "Invalid ENF settings");
    if (!detail::same_enf_cadence(reference.cadence_seconds, grid->hop_frames, audio.sample_rate)) {
        throw Error(ErrorCode::invalid_argument, "ENF reference cadence differs from the effective trace hop");
    }
    if (options.minimum_points < 3 || !std::ranges::all_of(reference.frequencies_hz, detail::usable_enf_frequency)) {
        throw Error(ErrorCode::invalid_argument, "Invalid ENF reference frequencies or minimum point count");
    }

    auto trace = trace_enf(audio, options.trace);
    for (auto& point : trace) point.center_frame += slice.frames.begin;
    const auto match = match_enf(trace, reference.frequencies_hz, options.minimum_points);
    return {audio.sample_rate, grid->hop_frames, std::move(trace), match};
}

void compare_enf_report(MeasurementComparison& comparison, const EnfAnalysisReport& saved, const EnfAnalysisReport& actual) {
    comparison.exact("sample_rate", saved.sample_rate, actual.sample_rate);
    comparison.exact("hop_frames", saved.hop_frames, actual.hop_frames);
    comparison.optional("match", saved.match, actual.match, [](MeasurementComparison& item, const EnfMatch& a, const EnfMatch& b) {
        item.exact("reference_offset", a.reference_offset, b.reference_offset);
        item.exact("matched_points", a.matched_points, b.matched_points);
        item.approximate("correlation", a.correlation, b.correlation);
    });
    comparison.sequence("trace", saved.trace, actual.trace, [](MeasurementComparison& item, const EnfPoint& a, const EnfPoint& b) {
        item.exact("center_frame", a.center_frame, b.center_frame);
        item.approximate("frequency_hz", a.frequency_hz, b.frequency_hz);
        item.approximate("prominence_db", a.prominence_db, b.prominence_db);
    });
}

AnalyzerVersion current_dtmf_version() {
    return {"dtmf", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
}

DtmfAnalysisReport run_case_dtmf(AudioView audio, const AnalysisSlice& slice, const DtmfOptions& options) {
    const auto window = detail::dtmf_window_frames(options, audio.sample_rate);
    if (!window) throw Error(ErrorCode::invalid_argument, "Invalid DTMF settings or sample rate");
    auto events = detail::detect_dtmf_with_options(audio, {}, options);
    for (auto& event : events) {
        event.frames.begin += slice.frames.begin;
        event.frames.end += slice.frames.begin;
    }
    return {audio.sample_rate, *window, std::move(events)};
}

void compare_dtmf_report(MeasurementComparison& comparison, const DtmfAnalysisReport& saved, const DtmfAnalysisReport& actual) {
    comparison.exact("sample_rate", saved.sample_rate, actual.sample_rate);
    comparison.exact("window_frames", saved.window_frames, actual.window_frames);
    comparison.sequence("events", saved.events, actual.events, [](MeasurementComparison& item, const DtmfEvent& a, const DtmfEvent& b) {
        item.exact("symbol", a.symbol, b.symbol);
        item.section("frames", [&] { compare_frames(item, a.frames, b.frames); });
        item.approximate("pair_energy_fraction", a.pair_energy_fraction, b.pair_energy_fraction);
    });
}

std::string read_case_json(const fs::path& path, std::string_view description) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw Error(ErrorCode::io, "Cannot open " + std::string(description));
    std::error_code error;
    const auto size = fs::file_size(path, error);
    const auto total = error ? std::nullopt : std::optional<std::uint64_t>{size};
    detail::OperationCounter progress(OperationStage::reading_case, OperationUnit::bytes, total, 1024 * 1024);
    std::string text;
    std::array<char, 64 * 1024> buffer{};
    while (input.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || input.gcount()) {
        text.append(buffer.data(), static_cast<std::size_t>(input.gcount()));
        progress.update(text.size());
    }
    if (input.bad() || !input.eof()) throw Error(ErrorCode::io, "Cannot read " + std::string(description));
    progress.finish(text.size());
    return text;
}

void write_case_json(const fs::path& path, std::string_view contents, std::string_view description, bool replace_existing) {
    const StagedFile stage(path);
    std::ofstream output(stage.path(), std::ios::binary);
    detail::OperationCounter progress(OperationStage::writing_case, OperationUnit::bytes, contents.size(), 1024 * 1024);
    for (std::size_t offset = 0; offset < contents.size();) {
        const auto count = std::min<std::size_t>(64 * 1024, contents.size() - offset);
        if (!output.write(contents.data() + offset, static_cast<std::streamsize>(count))) {
            throw Error(ErrorCode::io, "Cannot write " + std::string(description));
        }
        offset += count;
        progress.update(offset);
    }
    output.close();
    if (!output) throw Error(ErrorCode::io, "Cannot write " + std::string(description));
    progress.finish(contents.size());
    if (replace_existing) stage.publish(path);
    else stage.publish_new(path);
}

} // namespace

void save_case(const fs::path& manifest, const CaseDocument& document) {
    if (manifest.filename().empty()) throw Error(ErrorCode::invalid_argument, "Expected a case manifest file");
    const auto contents = serialize_case(document);
    protect_case_files(manifest, document, manifest.parent_path());
    std::error_code error;
    const bool exists = fs::exists(manifest, error);
    if (error) throw Error(ErrorCode::io, "Cannot inspect case manifest destination: " + error.message());
    if (exists) {
        try {
            static_cast<void>(load_case(manifest));
        } catch (const Error& failure) {
            if (failure.code() == ErrorCode::io || failure.code() == ErrorCode::cancelled) throw;
            throw Error(ErrorCode::integrity, "The existing output is not a recognized CyAudioLab case manifest");
        }
    }
    write_case_json(manifest, contents, "case manifest", true);
}

CaseDocument load_case(const fs::path& manifest) {
    auto document = parse_case(read_case_json(manifest, "case manifest"));
    detail::check_operation_cancelled();
    return document;
}

void save_case_replay(const fs::path& path, const CaseReplayReport& replay) {
    if (path.filename().empty()) throw Error(ErrorCode::invalid_argument, "Expected a case replay report file");
    const auto contents = serialize_case_replay(replay);
    std::error_code error;
    const bool exists = fs::exists(path, error);
    if (error) throw Error(ErrorCode::io, "Cannot inspect case replay destination: " + error.message());
    if (exists) {
        try {
            static_cast<void>(load_case_replay(path));
        } catch (const Error& failure) {
            if (failure.code() == ErrorCode::io || failure.code() == ErrorCode::cancelled) throw;
            throw Error(ErrorCode::integrity, "The existing output is not a supported CyAudioLab case replay report");
        }
    }
    write_case_json(path, contents, "case replay report", exists);
}

CaseReplayReport load_case_replay(const fs::path& path) {
    auto report = parse_case_replay(read_case_json(path, "case replay report"));
    detail::check_operation_cancelled();
    return report;
}

CaseExcerpt export_case_excerpt(const CaseDocument& document, const fs::path& directory, const AnalysisSlice& slice,
    std::string id, const fs::path& relative_path) {
    if (id.empty() || std::ranges::find(document.excerpts, id, &CaseExcerpt::id) != document.excerpts.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate case excerpt id");
    }
    const auto target = new_excerpt_destination(document, directory, relative_path);
    std::error_code error;
    const auto selected = read_source_selection(document, directory, slice);
    const StagedFile stage(target);
    write_excerpt(stage.path(), selected.audio.view());
    const auto size = fs::file_size(stage.path(), error);
    if (error) throw Error(ErrorCode::io, "Cannot determine case excerpt size: " + error.message());
    CaseExcerpt excerpt{std::move(id), slice, relative_path.lexically_normal(), sha256(stage.path()), size, selected.audio.sample_rate,
        ExcerptDerivation{current_excerpt_version(), selected.source_channels}};
    stage.publish_new(target);
    return excerpt;
}

bool verify_case_excerpt(const fs::path& directory, const CaseExcerpt& excerpt) {
    const auto file = path_under(directory, excerpt.relative_path);
    std::error_code error;
    const auto size = fs::file_size(file, error);
    if (error) throw Error(ErrorCode::io, "Cannot determine case excerpt size: " + error.message());
    return size == excerpt.byte_size && sha256(file) == excerpt.sha256;
}

static ExcerptReplayResult replay_excerpt(const CaseDocument& document, const fs::path& directory, std::string_view id,
    MeasurementDifferences* differences) {
    const auto& excerpt = find_excerpt(document, id);
    auto current = current_excerpt_version();
    if (excerpt.derivation && (excerpt.derivation->analyzer.id != current.id || excerpt.derivation->analyzer.revision != current.revision)) {
        throw Error(ErrorCode::unsupported, "The recorded excerpt exporter revision is unavailable in this build");
    }
    auto selected = read_source_selection(document, directory, excerpt.slice);
    auto digest = digest_excerpt(selected.audio.view());
    MeasurementComparison comparison(differences);
    comparison.exact("sample_rate", excerpt.sample_rate, selected.audio.sample_rate);
    comparison.exact("byte_size", excerpt.byte_size, digest.byte_size);
    comparison.exact("sha256", excerpt.sha256, digest.sha256);
    if (excerpt.derivation) comparison.exact("source_channels", excerpt.derivation->source_channels, selected.source_channels);
    return {std::move(selected.audio), std::move(digest.sha256), comparison.matches(), std::move(current)};
}

ExcerptReplayResult replay_case_excerpt(const CaseDocument& document, const fs::path& directory, std::string_view id) {
    return replay_excerpt(document, directory, id, nullptr);
}

RecordedAnalysis record_case_analysis(const CaseDocument& document, const fs::path& directory, const AnalysisSlice& slice,
    std::string id, const ReplaySettings& settings, std::optional<std::string> excerpt_id) {
    if (id.empty() || std::ranges::find(document.analyses, id, &RecordedAnalysis::id) != document.analyses.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate case analysis id");
    }
    const auto audio = read_recording_input(document, directory, slice, excerpt_id);
    return {std::move(id), slice, std::move(excerpt_id), current_version(settings), settings, run(audio.view(), slice, settings)};
}

static ReplayResult replay_analysis(const CaseDocument& document, const fs::path& directory, std::string_view id, ReplayInput input,
    MeasurementDifferences* differences) {
    const auto record = std::ranges::find(document.analyses, id, &RecordedAnalysis::id);
    if (record == document.analyses.end()) throw Error(ErrorCode::invalid_argument, "Unknown recorded analysis");
    auto current = current_version(record->settings);
    const auto& saved = record->analyzer;
    if (saved.id != current.id || saved.revision != current.revision) {
        throw Error(ErrorCode::unsupported, "The recorded analyzer revision is unavailable in this build");
    }

    const auto audio = read_replay_input(document, directory, record->slice, record->excerpt_id, input);
    auto measurements = run(audio.view(), record->slice, record->settings);
    MeasurementComparison comparison(differences);
    compare_measurements(comparison, record->measurements, measurements);
    return {std::move(measurements), comparison.matches(), std::move(current)};
}

ReplayResult replay_case_analysis(const CaseDocument& document, const fs::path& directory, std::string_view id, ReplayInput input) {
    return replay_analysis(document, directory, id, input, nullptr);
}

RecordedFilteredExcerpt record_case_filtered_excerpt(const CaseDocument& document, const fs::path& directory,
    const AnalysisSlice& slice, std::string id, FrequencyBand band, const fs::path& relative_path,
    std::optional<std::string> excerpt_id) {
    if (id.empty() || std::ranges::find(document.filtered_excerpts, id, &RecordedFilteredExcerpt::id) != document.filtered_excerpts.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate filtered excerpt id");
    }
    const auto target = new_excerpt_destination(document, directory, relative_path);
    const auto input = read_recording_input(document, directory, slice, excerpt_id);
    const auto filtered = listen_band(input.view(), band);
    const StagedFile stage(target);
    write_excerpt(stage.path(), filtered.view());
    RecordedFilteredExcerpt result{std::move(id), slice, std::move(excerpt_id), current_filtered_excerpt_version(),
        band, relative_path.lexically_normal(), sha256(stage.path()), filtered.sample_rate};
    stage.publish_new(target);
    return result;
}

bool verify_case_filtered_excerpt(const fs::path& directory, const RecordedFilteredExcerpt& excerpt) {
    return sha256(path_under(directory, excerpt.relative_path)) == excerpt.sha256;
}

static FilteredExcerptReplayResult replay_filtered_excerpt(const CaseDocument& document, const fs::path& directory,
    std::string_view id, ReplayInput input, MeasurementDifferences* differences) {
    const auto record = std::ranges::find(document.filtered_excerpts, id, &RecordedFilteredExcerpt::id);
    if (record == document.filtered_excerpts.end()) throw Error(ErrorCode::invalid_argument, "Unknown recorded filtered excerpt");
    auto current = current_filtered_excerpt_version();
    if (record->analyzer.id != current.id || record->analyzer.revision != current.revision) {
        throw Error(ErrorCode::unsupported, "The recorded analyzer revision is unavailable in this build");
    }
    const auto audio = read_replay_input(document, directory, record->slice, record->excerpt_id, input);
    auto filtered = listen_band(audio.view(), record->band);
    auto digest = digest_excerpt(filtered.view());
    MeasurementComparison comparison(differences);
    comparison.exact("sample_rate", record->sample_rate, filtered.sample_rate);
    comparison.exact("sha256", record->sha256, digest.sha256);
    return {std::move(filtered), std::move(digest.sha256), comparison.matches(), std::move(current)};
}

FilteredExcerptReplayResult replay_case_filtered_excerpt(const CaseDocument& document, const fs::path& directory,
    std::string_view id, ReplayInput input) {
    return replay_filtered_excerpt(document, directory, id, input, nullptr);
}

namespace {

// Progress and cancellation of the active operation, for plugins.
class CasePluginContext final : public PluginContext {
public:
    explicit CasePluginContext(bool report_progress) {
        if (report_progress) counter_.emplace(OperationStage::analyzing, OperationUnit::items, 1000, 10);
    }
    [[nodiscard]] bool cancelled() const override { return detail::operation_stop_requested(); }
    void progress(double fraction) override {
        if (counter_) counter_->update(static_cast<std::uint64_t>(std::clamp(fraction, 0.0, 1.0) * 1000));
        else detail::check_operation_cancelled();
    }

private:
    std::optional<detail::OperationCounter> counter_;
};

AnalyzerVersion current_plugin_version(const PluginDescriptor& descriptor) {
    return {"plugin:" + descriptor.id, 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
}

AnalyzerVersion current_processed_excerpt_version() {
    return {"processed_excerpt", 1, CYAUDIOLAB_VERSION, ffmpeg_version()};
}

const PluginEntry& installed_plugin(const PluginRegistry& plugins, std::string_view id, std::string_view version,
    const std::optional<std::string>& library_sha256) {
    const auto* entry = plugins.find(id);
    if (!entry) throw Error(ErrorCode::unsupported, "Plugin " + std::string(id) + " is not installed");
    const auto& installed = entry->plugin->descriptor().version;
    if (installed != version) {
        throw Error(ErrorCode::unsupported, "Plugin " + std::string(id) + " version " + installed + " is installed; the case used version "
            + std::string(version));
    }
    if (library_sha256 && entry->origin.sha256 != *library_sha256) {
        throw Error(ErrorCode::unsupported, "The installed library of plugin " + std::string(id) + " differs from the recorded one");
    }
    return *entry;
}

struct TrackAudio {
    AudioBuffer audio;
    int source_channels{};
};

// Reads a range, or the whole track when frames is empty. An empty channel keeps every channel.
TrackAudio read_track_audio(const SourceFile& registered_source, const fs::path& directory, int stream_index,
    std::optional<FrameRange> frames, std::optional<ChannelSelection> channel) {
    TrackAudio result{{{}, 0, 1}, 0};
    const OperationControl block_control{detail::operation_stop_token(), {}};
    const auto append = [&](AudioView block) {
        const detail::OperationScope scope(block_control);
        if (channel) {
            const auto selected = select_audio(block, {{}, *channel});
            result.audio.interleaved.insert(result.audio.interleaved.end(), selected.interleaved.begin(), selected.interleaved.end());
        } else {
            result.audio.channels = block.channels;
            result.audio.interleaved.insert(result.audio.interleaved.end(), block.interleaved.begin(), block.interleaved.end());
        }
    };
    if (frames) {
        const auto decoded = decode_case_range(registered_source, directory, stream_index, *frames, append);
        result.audio.sample_rate = decoded.track.sample_rate;
        result.source_channels = decoded.track.channels;
        if (!channel) result.audio.channels = decoded.track.channels;
        return result;
    }
    if (stream_index < 0) throw Error(ErrorCode::invalid_argument, "Plugin input requires a track");
    auto source = registered_source;
    source.path = directory / source.path;
    const auto before = verify_input_source(source);
    const auto decoded = decode_blocks(source.path, [&](const AudioBlock& block) {
        append(block.audio);
        return true;
    }, {stream_index, {}});
    check_input_source_time(source.path, before);
    if (decoded.frames_decoded == 0) throw Error(ErrorCode::invalid_argument, "The plugin input track is empty");
    result.audio.sample_rate = decoded.track.sample_rate;
    result.source_channels = decoded.track.channels;
    if (!channel) result.audio.channels = decoded.track.channels;
    return result;
}

std::optional<TrackAudio> read_plugin_reference(const CaseDocument& document, const fs::path& directory,
    const std::optional<PluginReference>& reference) {
    if (!reference) return {};
    const auto& source = find_source(document, reference->source_sha256);
    return read_track_audio(source, directory, reference->stream_index, reference->frames, reference->channel);
}

struct PluginRunOutput {
    PluginResult result;
    AnalysisSlice slice;
    PluginParameters parameters;
};

PluginRunOutput run_case_plugin(const CaseDocument& document, const fs::path& directory, const PluginEntry& entry,
    const AnalysisSlice& slice, const PluginRun& run, bool report_progress) {
    const auto& descriptor = entry.plugin->descriptor();
    if (descriptor.kind != PluginKind::analyzer) throw Error(ErrorCode::invalid_argument, descriptor.label + " is not an analysis");
    if (descriptor.requires_band && !run.band) throw Error(ErrorCode::invalid_argument, descriptor.label + " needs a frequency band");
    if (descriptor.requires_regions && run.regions.empty()) {
        throw Error(ErrorCode::invalid_argument, descriptor.label + " needs a region drawn on the spectrogram");
    }
    if (descriptor.requires_reference && !run.reference) {
        throw Error(ErrorCode::invalid_argument, descriptor.label + " needs " + (descriptor.reference_label.empty()
            ? std::string("a reference") : descriptor.reference_label));
    }
    PluginRunOutput output{{}, slice, resolve_parameters(descriptor, run.parameters)};
    const auto& source = find_source(document, slice.source_sha256);
    const auto track = std::ranges::find(source.media.audio_tracks, slice.stream_index, &AudioTrack::stream_index);
    PluginRequest request;
    request.parameters = output.parameters;
    request.band = descriptor.uses_band ? run.band : std::nullopt;
    if (descriptor.uses_regions) request.regions = run.regions;
    const auto channel = descriptor.multichannel ? std::nullopt : std::optional{slice.channel};
    TrackAudio input{{{}, track != source.media.audio_tracks.end() ? track->sample_rate : 0, 1},
        track != source.media.audio_tracks.end() ? track->channels : 0};
    std::optional<fs::file_time_type> file_time;
    switch (descriptor.scope) {
    case PluginScope::file: {
        auto located = source;
        located.path = directory / source.path;
        file_time = verify_input_source(located);
        request.file = located.path;
        output.slice.frames = {};
        break;
    }
    case PluginScope::whole_track:
        input = read_track_audio(source, directory, slice.stream_index, {}, channel);
        output.slice.frames = {0, input.audio.view().frame_count()};
        break;
    case PluginScope::selection:
        input = read_track_audio(source, directory, slice.stream_index, slice.frames, channel);
        break;
    }
    request.input = {input.audio.view(), output.slice.frames.begin, input.source_channels};
    const auto reference = descriptor.reference != PluginReferenceKind::none
        ? read_plugin_reference(document, directory, run.reference) : std::nullopt;
    if (reference) {
        request.reference = PluginAudio{reference->audio.view(),
            run.reference->frames ? run.reference->frames->begin : 0, reference->source_channels};
    }
    CasePluginContext context(report_progress);
    output.result = entry.plugin->analyze(request, context);
    if (file_time) check_input_source_time(request.file, *file_time);
    return output;
}

void compare_number(MeasurementComparison& comparison, std::string_view field, double recorded, double replayed, double tolerance) {
    if (!std::isfinite(recorded) || !std::isfinite(replayed)) {
        comparison.exact(field, std::isfinite(recorded), std::isfinite(replayed));
        return;
    }
    if (tolerance > 0) comparison.approximate(field, recorded, replayed, tolerance, 0);
    else comparison.approximate(field, recorded, replayed, 1e-12, 1e-6);
}

void compare_plugin_result(MeasurementComparison& comparison, const PluginResult& saved, const PluginResult& actual) {
    comparison.exact("summary", saved.summary, actual.summary);
    comparison.sequence("metrics", saved.metrics, actual.metrics, [](MeasurementComparison& item, const PluginMetric& a, const PluginMetric& b) {
        item.exact("id", a.id, b.id);
        compare_number(item, "value", a.value, b.value, a.tolerance);
    });
    const auto frame_tolerance = saved.event_frame_tolerance;
    const auto frames = [frame_tolerance](MeasurementComparison& item, std::string_view field, const FrameRange& a, const FrameRange& b) {
        const auto distance = [](std::uint64_t x, std::uint64_t y) { return x > y ? x - y : y - x; };
        if (distance(a.begin, b.begin) > frame_tolerance || distance(a.end, b.end) > frame_tolerance) {
            item.section(field, [&] {
                item.exact("begin", a.begin, b.begin);
                item.exact("end", a.end, b.end);
            });
        }
    };
    comparison.sequence("events", saved.events, actual.events, [&](MeasurementComparison& item, const PluginEvent& a, const PluginEvent& b) {
        item.exact("kind", a.kind, b.kind);
        frames(item, "frames", a.frames, b.frames);
        item.exact("related_present", a.related.has_value(), b.related.has_value());
        if (a.related && b.related) frames(item, "related", *a.related, *b.related);
        compare_number(item, "score", a.score, b.score, 0);
    });
    comparison.sequence("series", saved.series, actual.series, [](MeasurementComparison& item, const PluginSeries& a, const PluginSeries& b) {
        item.exact("id", a.id, b.id);
        item.exact("points", a.y.size(), b.y.size());
        const auto length = std::min({a.x.size(), b.x.size(), a.y.size(), b.y.size()});
        std::size_t reported = 0;
        for (std::size_t i = 0; i < length && reported < 8; ++i) {
            if (i % 16384 == 0) detail::check_operation_cancelled();
            MeasurementComparison probe(nullptr);
            compare_number(probe, "x", a.x[i], b.x[i], 0);
            compare_number(probe, "y", a.y[i], b.y[i], a.tolerance);
            if (!probe.matches()) {
                item.section("point " + std::to_string(i), [&] {
                    compare_number(item, "x", a.x[i], b.x[i], 0);
                    compare_number(item, "y", a.y[i], b.y[i], a.tolerance);
                });
                ++reported;
            }
        }
    });
    comparison.sequence("tables", saved.tables, actual.tables, [](MeasurementComparison& item, const PluginTable& a, const PluginTable& b) {
        item.exact("id", a.id, b.id);
        item.exact("rows", a.rows.size(), b.rows.size());
        item.exact("content", a.rows == b.rows && a.columns == b.columns, true);
    });
    comparison.exact("notes", saved.notes == actual.notes, true);
}

PluginReplayResult replay_plugin(const CaseDocument& document, const fs::path& directory, const PluginRegistry& plugins,
    std::string_view id, MeasurementDifferences* differences) {
    const auto record = std::ranges::find(document.plugin_analyses, id, &RecordedPluginAnalysis::id);
    if (record == document.plugin_analyses.end()) throw Error(ErrorCode::invalid_argument, "Unknown recorded plugin analysis");
    const auto& entry = installed_plugin(plugins, record->plugin_id, record->plugin_version, record->plugin_sha256);
    const PluginRun run{record->plugin_id, record->parameters, record->band, record->regions, record->reference};
    auto output = run_case_plugin(document, directory, entry, record->slice, run, false);
    MeasurementComparison comparison(differences);
    comparison.exact("frames.begin", record->slice.frames.begin, output.slice.frames.begin);
    comparison.exact("frames.end", record->slice.frames.end, output.slice.frames.end);
    comparison.section("result", [&] { compare_plugin_result(comparison, record->result, output.result); });
    return {std::move(output.result), comparison.matches()};
}

struct ChainOutput {
    AudioBuffer audio;
    std::vector<ProcessingStep> steps;
};

ChainOutput run_case_chain(const CaseDocument& document, const fs::path& directory, const PluginRegistry& plugins,
    const AnalysisSlice& slice, std::span<const PluginRun> chain, std::span<const ProcessingStep> recorded = {}) {
    if (chain.empty()) throw Error(ErrorCode::invalid_argument, "A processed excerpt needs at least one processing step");
    ChainOutput output;
    for (std::size_t index = 0; index < chain.size(); ++index) {
        const auto& run = chain[index];
        const PluginEntry* entry = nullptr;
        if (!recorded.empty()) {
            entry = &installed_plugin(plugins, recorded[index].plugin_id, recorded[index].plugin_version, recorded[index].plugin_sha256);
        } else {
            entry = plugins.find(run.plugin_id);
            if (!entry) throw Error(ErrorCode::unsupported, "Plugin " + run.plugin_id + " is not installed");
        }
        const auto& descriptor = entry->plugin->descriptor();
        if (descriptor.kind != PluginKind::processor) throw Error(ErrorCode::invalid_argument, descriptor.label + " is not a processor");
        output.steps.push_back({descriptor.id, descriptor.label, descriptor.version, entry->origin.builtin ? std::nullopt : std::optional{entry->origin.sha256},
            resolve_parameters(descriptor, run.parameters), descriptor.uses_band ? run.band : std::nullopt,
            descriptor.uses_regions ? run.regions : std::vector<TimeFrequencyRegion>{},
            descriptor.reference != PluginReferenceKind::none ? run.reference : std::nullopt});
    }
    const auto* first = plugins.find(chain.front().plugin_id);
    const bool all_channels = first && first->plugin->descriptor().multichannel;
    const auto& source = find_source(document, slice.source_sha256);
    const auto input = read_track_audio(source, directory, slice.stream_index, slice.frames,
        all_channels ? std::nullopt : std::optional{slice.channel});
    std::vector<TrackAudio> references;
    references.reserve(chain.size());
    const auto reader = [&](const PluginReference& reference) -> std::optional<PluginAudio> {
        auto audio = read_plugin_reference(document, directory, reference);
        if (!audio) return {};
        references.push_back(std::move(*audio));
        return PluginAudio{references.back().audio.view(), reference.frames ? reference.frames->begin : 0, references.back().source_channels};
    };
    std::vector<PluginRun> resolved;
    for (const auto& step : output.steps) resolved.push_back({step.plugin_id, step.parameters, step.band, step.regions, step.reference});
    CasePluginContext context(recorded.empty());
    output.audio = apply_processing(plugins, {input.audio.view(), slice.frames.begin, input.source_channels}, resolved, context, reader);
    return output;
}

ProcessedExcerptReplayResult replay_processed_excerpt(const CaseDocument& document, const fs::path& directory,
    const PluginRegistry& plugins, std::string_view id, MeasurementDifferences* differences) {
    const auto record = std::ranges::find(document.processed_excerpts, id, &RecordedProcessedExcerpt::id);
    if (record == document.processed_excerpts.end()) throw Error(ErrorCode::invalid_argument, "Unknown processed excerpt");
    std::vector<PluginRun> chain;
    for (const auto& step : record->chain) chain.push_back({step.plugin_id, step.parameters, step.band, step.regions, step.reference});
    auto output = run_case_chain(document, directory, plugins, record->slice, chain, record->chain);
    const auto path = path_under(directory, record->relative_path);
    if (sha256(path) != record->sha256) throw Error(ErrorCode::integrity, "The processed excerpt file failed its SHA-256 check");
    const auto saved = decode(path, {{}, record->frames + 1});
    MeasurementComparison comparison(differences);
    comparison.exact("sample_rate", record->sample_rate, output.audio.sample_rate);
    comparison.exact("frames", saved.audio.view().frame_count(), output.audio.view().frame_count());
    double largest = 0;
    if (saved.audio.channels == 1 && saved.audio.interleaved.size() == output.audio.interleaved.size()) {
        for (std::size_t i = 0; i < saved.audio.interleaved.size(); ++i) {
            if (i % 65536 == 0) detail::check_operation_cancelled();
            largest = std::max(largest, static_cast<double>(std::abs(saved.audio.interleaved[i] - output.audio.interleaved[i])));
        }
        comparison.approximate("max_sample_difference", 0.0, largest, 1e-5, 0);
    } else {
        comparison.exact("channels", 1, saved.audio.channels);
    }
    return {std::move(output.audio), comparison.matches(), largest};
}

} // namespace

RecordedPluginAnalysis record_case_plugin_analysis(const CaseDocument& document, const fs::path& directory,
    const PluginRegistry& plugins, const AnalysisSlice& slice, const PluginRun& run, std::string id) {
    if (id.empty() || std::ranges::find(document.plugin_analyses, id, &RecordedPluginAnalysis::id) != document.plugin_analyses.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate plugin analysis id");
    }
    const auto* entry = plugins.find(run.plugin_id);
    if (!entry) throw Error(ErrorCode::unsupported, "Plugin " + run.plugin_id + " is not installed");
    const auto& descriptor = entry->plugin->descriptor();
    auto output = run_case_plugin(document, directory, *entry, slice, run, true);
    RecordedPluginAnalysis record;
    record.id = std::move(id);
    record.plugin_id = descriptor.id;
    record.plugin_label = descriptor.label;
    record.plugin_version = descriptor.version;
    if (!entry->origin.builtin) record.plugin_sha256 = entry->origin.sha256;
    record.slice = output.slice;
    record.band = descriptor.uses_band ? run.band : std::nullopt;
    if (descriptor.uses_regions) record.regions = run.regions;
    if (descriptor.reference != PluginReferenceKind::none) record.reference = run.reference;
    record.parameters = std::move(output.parameters);
    record.analyzer = current_plugin_version(descriptor);
    record.result = std::move(output.result);
    return record;
}

PluginReplayResult replay_case_plugin_analysis(const CaseDocument& document, const fs::path& directory,
    const PluginRegistry& plugins, std::string_view id) {
    return replay_plugin(document, directory, plugins, id, nullptr);
}

RecordedProcessedExcerpt record_case_processed_excerpt(const CaseDocument& document, const fs::path& directory,
    const PluginRegistry& plugins, const AnalysisSlice& slice, std::span<const PluginRun> chain, const fs::path& relative_path,
    std::string id) {
    if (id.empty() || std::ranges::find(document.processed_excerpts, id, &RecordedProcessedExcerpt::id) != document.processed_excerpts.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate processed excerpt id");
    }
    if (slice.frames.begin >= slice.frames.end) throw Error(ErrorCode::invalid_argument, "A processed excerpt needs a frame range");
    const auto target = new_excerpt_destination(document, directory, relative_path);
    auto output = run_case_chain(document, directory, plugins, slice, chain);
    const StagedFile stage(target);
    write_excerpt(stage.path(), output.audio.view());
    RecordedProcessedExcerpt record;
    record.id = std::move(id);
    record.slice = slice;
    record.chain = std::move(output.steps);
    record.analyzer = current_processed_excerpt_version();
    record.relative_path = relative_path.lexically_normal();
    record.sha256 = sha256(stage.path());
    record.byte_size = fs::file_size(stage.path());
    record.sample_rate = output.audio.sample_rate;
    record.frames = output.audio.view().frame_count();
    stage.publish_new(target);
    return record;
}

ProcessedExcerptReplayResult replay_case_processed_excerpt(const CaseDocument& document, const fs::path& directory,
    const PluginRegistry& plugins, std::string_view id) {
    return replay_processed_excerpt(document, directory, plugins, id, nullptr);
}

RecordedChannelStats record_case_channel_stats(const CaseDocument& document, const fs::path& directory,
    std::string_view source_sha256, int stream_index, FrameRange frames, std::string id, const StatsSettings& settings) {
    if (id.empty() || std::ranges::find(document.channel_stats, id, &RecordedChannelStats::id) != document.channel_stats.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate channel statistics id");
    }
    const auto& source = find_source(document, source_sha256);
    return {std::move(id), source.sha256, stream_index, frames, current_channel_stats_version(), settings,
        run_case_channel_stats(source, directory, stream_index, frames, settings)};
}

static ChannelStatsReplayResult replay_channel_stats(const CaseDocument& document, const fs::path& directory, std::string_view id,
    MeasurementDifferences* differences) {
    const auto record = std::ranges::find(document.channel_stats, id, &RecordedChannelStats::id);
    if (record == document.channel_stats.end()) throw Error(ErrorCode::invalid_argument, "Unknown recorded channel statistics");
    auto current = current_channel_stats_version();
    if (record->analyzer.id != current.id || record->analyzer.revision != current.revision) {
        throw Error(ErrorCode::unsupported, "The recorded analyzer revision is unavailable in this build");
    }
    const auto& source = find_source(document, record->source_sha256);
    auto channels = run_case_channel_stats(source, directory, record->stream_index, record->frames, record->settings);
    MeasurementComparison comparison(differences);
    comparison.sequence("channels", record->channels, channels, compare_signal_stats);
    return {std::move(channels), comparison.matches(), std::move(current)};
}

ChannelStatsReplayResult replay_case_channel_stats(const CaseDocument& document, const fs::path& directory, std::string_view id) {
    return replay_channel_stats(document, directory, id, nullptr);
}

RecordedSpeechDetection record_case_speech_detection(const CaseDocument& document, const fs::path& directory,
    const ModelStore& store, const AnalysisSlice& slice, std::string id, const CaseSpeechDetectionOptions& options,
    const DownloadProgress& progress, std::stop_token stop) {
    if (id.empty() || std::ranges::find(document.speech_detections, id, &RecordedSpeechDetection::id) !=
        document.speech_detections.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate speech detection id");
    }
    if (stop.stop_requested()) throw Error(ErrorCode::cancelled, "Speech detection cancelled");
    auto runtime = detail::onnx_runtime_version();
    const auto audio = read_recording_input(document, directory, slice, options.excerpt_id);
    auto analysis = run_case_speech(store, audio.view(), slice, options.thresholds, options.allow_download, progress, stop);
    return {std::move(id), slice, options.excerpt_id, current_speech_version(), std::move(runtime),
        std::move(analysis.model_id), std::move(analysis.model_version), std::move(analysis.model_sha256),
        options.thresholds, std::move(analysis.result)};
}

static SpeechDetectionReplayResult replay_speech_detection(const CaseDocument& document, const fs::path& directory,
    const ModelStore& store, std::string_view id, ReplayInput input, std::stop_token stop, MeasurementDifferences* differences) {
    const auto record = std::ranges::find(document.speech_detections, id, &RecordedSpeechDetection::id);
    if (record == document.speech_detections.end()) throw Error(ErrorCode::invalid_argument, "Unknown recorded speech detection");
    if (stop.stop_requested()) throw Error(ErrorCode::cancelled, "Speech detection cancelled");
    auto current = current_speech_version();
    if (record->analyzer.id != current.id || record->analyzer.revision != current.revision) {
        throw Error(ErrorCode::unsupported, "The recorded speech analyzer revision is unavailable in this build");
    }
    const auto& model = speech_detector_model();
    if (record->model_id != model.id || record->model_version != model.version || record->model_sha256 != model.sha256) {
        throw Error(ErrorCode::unsupported, "The recorded speech model is unavailable in this build");
    }
    auto runtime = detail::onnx_runtime_version();
    const auto audio = read_replay_input(document, directory, record->slice, record->excerpt_id, input);
    auto analysis = run_case_speech(store, audio.view(), record->slice, record->thresholds, false, {}, stop);
    MeasurementComparison comparison(differences);
    compare_speech_result(comparison, record->result, analysis.result);
    return {std::move(analysis), comparison.matches(), std::move(current), std::move(runtime)};
}

SpeechDetectionReplayResult replay_case_speech_detection(const CaseDocument& document, const fs::path& directory,
    const ModelStore& store, std::string_view id, ReplayInput input, std::stop_token stop) {
    return replay_speech_detection(document, directory, store, id, input, stop, nullptr);
}

RecordedDiscontinuityInspection record_case_discontinuities(const CaseDocument& document, const fs::path& directory,
    std::string_view source_sha256, std::string id, const DiscontinuityOptions& options) {
    if (id.empty() || std::ranges::find(document.discontinuity_inspections, id, &RecordedDiscontinuityInspection::id) !=
        document.discontinuity_inspections.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate discontinuity inspection id");
    }
    const auto& source = find_source(document, source_sha256);
    auto report = run_case_discontinuities(source, directory, options);
    auto recorded_options = options;
    recorded_options.decode.stream_index = report.source.track.stream_index;
    return {std::move(id), source.sha256, current_discontinuity_version(), recorded_options, std::move(report)};
}

static DiscontinuityReplayResult replay_discontinuities(const CaseDocument& document, const fs::path& directory,
    std::string_view id, MeasurementDifferences* differences) {
    const auto record = std::ranges::find(document.discontinuity_inspections, id, &RecordedDiscontinuityInspection::id);
    if (record == document.discontinuity_inspections.end()) throw Error(ErrorCode::invalid_argument, "Unknown discontinuity inspection");
    auto current = current_discontinuity_version();
    if (record->analyzer.id != current.id || record->analyzer.revision != current.revision) {
        throw Error(ErrorCode::unsupported, "The recorded discontinuity analyzer revision is unavailable in this build");
    }
    auto report = run_case_discontinuities(find_source(document, record->source_sha256), directory, record->options);
    MeasurementComparison comparison(differences);
    compare_discontinuity_report(comparison, record->report, report);
    return {std::move(report), comparison.matches(), std::move(current)};
}

DiscontinuityReplayResult replay_case_discontinuities(const CaseDocument& document, const fs::path& directory, std::string_view id) {
    return replay_discontinuities(document, directory, id, nullptr);
}

RecordedComparison record_case_comparison(const CaseDocument& document, const fs::path& directory,
    std::string_view reference_sha256, std::string_view compared_sha256, std::string id, const ComparisonOptions& options,
    const DecodeOptions& reference_decode, const DecodeOptions& compared_decode) {
    if (id.empty() || std::ranges::find(document.comparisons, id, &RecordedComparison::id) != document.comparisons.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate recording comparison id");
    }
    auto run = run_case_comparison(directory, find_source(document, reference_sha256), find_source(document, compared_sha256),
        options, reference_decode, compared_decode);
    return {std::move(id), std::move(run.reference), std::move(run.compared), current_comparison_version(),
        options, std::move(run.report)};
}

static ComparisonReplayResult replay_comparison(const CaseDocument& document, const fs::path& directory, std::string_view id,
    MeasurementDifferences* differences) {
    const auto record = std::ranges::find(document.comparisons, id, &RecordedComparison::id);
    if (record == document.comparisons.end()) throw Error(ErrorCode::invalid_argument, "Unknown recording comparison");
    auto current = current_comparison_version();
    if (record->analyzer.id != current.id || record->analyzer.revision != current.revision) {
        throw Error(ErrorCode::unsupported, "The recorded comparison analyzer revision is unavailable in this build");
    }
    auto run = run_case_comparison(directory, find_source(document, record->reference.source_sha256),
        find_source(document, record->compared.source_sha256), record->options, record->reference.decode, record->compared.decode);
    MeasurementComparison comparison(differences);
    const auto compare_extent = [&](std::string_view name, const CaseComparisonInput& a, const CaseComparisonInput& b) {
        comparison.section(name, [&] {
            comparison.exact("stream_index", a.decode.stream_index, b.decode.stream_index);
            comparison.exact("frames_decoded", a.frames_decoded, b.frames_decoded);
        });
    };
    compare_extent("reference", record->reference, run.reference);
    compare_extent("compared", record->compared, run.compared);
    compare_comparison_report(comparison, record->report, run.report);
    return {std::move(run.report), comparison.matches(), std::move(current)};
}

ComparisonReplayResult replay_case_comparison(const CaseDocument& document, const fs::path& directory, std::string_view id) {
    return replay_comparison(document, directory, id, nullptr);
}

RecordedEncodingInspection record_case_wave_inspection(const CaseDocument& document, const fs::path& directory,
    std::string_view source_sha256, std::string id) {
    return record_case_encoding(document, directory, source_sha256, {}, std::move(id), EncodingInspector::wave);
}

RecordedEncodingInspection record_case_mp3_inspection(const CaseDocument& document, const fs::path& directory,
    std::string_view source_sha256, std::string id) {
    return record_case_encoding(document, directory, source_sha256, {}, std::move(id), EncodingInspector::mp3);
}

RecordedEncodingInspection record_case_mp3_comparison(const CaseDocument& document, const fs::path& directory,
    std::string_view reference_sha256, std::string_view examined_sha256, std::string id) {
    return record_case_encoding(document, directory, examined_sha256, reference_sha256, std::move(id), EncodingInspector::mp3_comparison);
}

static EncodingInspectionReplayResult replay_encoding_inspection(const CaseDocument& document, const fs::path& directory,
    std::string_view id, MeasurementDifferences* differences) {
    const auto record = std::ranges::find(document.encoding_inspections, id, &RecordedEncodingInspection::id);
    if (record == document.encoding_inspections.end()) throw Error(ErrorCode::invalid_argument, "Unknown encoding inspection");
    if (record->report.valueless_by_exception()) throw Error(ErrorCode::format, "Missing recorded encoding report");
    const auto inspector = static_cast<EncodingInspector>(record->report.index());
    auto current = current_encoding_version(inspector);
    if (record->analyzer.id != current.id || record->analyzer.revision != current.revision) {
        throw Error(ErrorCode::unsupported, "The recorded encoding analyzer revision is unavailable in this build");
    }
    auto report = run_case_encoding(document, directory, record->source_sha256, record->reference_sha256, inspector);
    MeasurementComparison comparison(differences);
    compare_encoding_report(comparison, record->report, report);
    return {std::move(report), comparison.matches(), std::move(current)};
}

EncodingInspectionReplayResult replay_case_encoding_inspection(const CaseDocument& document, const fs::path& directory, std::string_view id) {
    return replay_encoding_inspection(document, directory, id, nullptr);
}

RecordedLsbInspection record_case_lsb_inspection(const CaseDocument& document, const fs::path& directory,
    std::string_view source_sha256, std::string id, std::optional<FrameRange> frames) {
    if (id.empty() || std::ranges::find(document.lsb_inspections, id, &RecordedLsbInspection::id) != document.lsb_inspections.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate LSB inspection id");
    }
    const auto& source = find_source(document, source_sha256);
    return {std::move(id), source.sha256, current_lsb_version(), run_case_lsb(source, directory, frames)};
}

static LsbInspectionReplayResult replay_lsb_inspection(const CaseDocument& document, const fs::path& directory, std::string_view id,
    MeasurementDifferences* differences) {
    const auto record = std::ranges::find(document.lsb_inspections, id, &RecordedLsbInspection::id);
    if (record == document.lsb_inspections.end()) throw Error(ErrorCode::invalid_argument, "Unknown LSB inspection");
    auto current = current_lsb_version();
    if (record->analyzer.id != current.id || record->analyzer.revision != current.revision) {
        throw Error(ErrorCode::unsupported, "The recorded LSB analyzer revision is unavailable in this build");
    }
    auto report = run_case_lsb(find_source(document, record->source_sha256), directory, record->report.frames);
    MeasurementComparison comparison(differences);
    compare_lsb_report(comparison, record->report, report);
    return {std::move(report), comparison.matches(), std::move(current)};
}

LsbInspectionReplayResult replay_case_lsb_inspection(const CaseDocument& document, const fs::path& directory, std::string_view id) {
    return replay_lsb_inspection(document, directory, id, nullptr);
}

RecordedEnfAnalysis record_case_enf(const CaseDocument& document, const fs::path& directory, const AnalysisSlice& slice,
    std::string id, const EnfReference& reference, const CaseEnfOptions& options) {
    if (id.empty() || std::ranges::find(document.enf_analyses, id, &RecordedEnfAnalysis::id) != document.enf_analyses.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate ENF analysis id");
    }
    const auto audio = read_source(document, directory, slice);
    return {std::move(id), slice, current_enf_version(), options, reference, run_case_enf(audio.view(), slice, reference, options)};
}

static EnfReplayResult replay_enf(const CaseDocument& document, const fs::path& directory, std::string_view id,
    MeasurementDifferences* differences) {
    const auto record = std::ranges::find(document.enf_analyses, id, &RecordedEnfAnalysis::id);
    if (record == document.enf_analyses.end()) throw Error(ErrorCode::invalid_argument, "Unknown ENF analysis");
    auto current = current_enf_version();
    if (record->analyzer.id != current.id || record->analyzer.revision != current.revision) {
        throw Error(ErrorCode::unsupported, "The recorded ENF analyzer revision is unavailable in this build");
    }
    const auto audio = read_source(document, directory, record->slice);
    auto report = run_case_enf(audio.view(), record->slice, record->reference, record->options);
    MeasurementComparison comparison(differences);
    compare_enf_report(comparison, record->report, report);
    return {std::move(report), comparison.matches(), std::move(current)};
}

EnfReplayResult replay_case_enf(const CaseDocument& document, const fs::path& directory, std::string_view id) {
    return replay_enf(document, directory, id, nullptr);
}

RecordedDtmfAnalysis record_case_dtmf(const CaseDocument& document, const fs::path& directory, const AnalysisSlice& slice,
    std::string id, const DtmfOptions& options) {
    if (id.empty() || std::ranges::find(document.dtmf_analyses, id, &RecordedDtmfAnalysis::id) != document.dtmf_analyses.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate DTMF analysis id");
    }
    const auto audio = read_source(document, directory, slice);
    return {std::move(id), slice, current_dtmf_version(), options, run_case_dtmf(audio.view(), slice, options)};
}

static DtmfReplayResult replay_dtmf(const CaseDocument& document, const fs::path& directory, std::string_view id,
    MeasurementDifferences* differences) {
    const auto record = std::ranges::find(document.dtmf_analyses, id, &RecordedDtmfAnalysis::id);
    if (record == document.dtmf_analyses.end()) throw Error(ErrorCode::invalid_argument, "Unknown DTMF analysis");
    auto current = current_dtmf_version();
    if (record->analyzer.id != current.id || record->analyzer.revision != current.revision) {
        throw Error(ErrorCode::unsupported, "The recorded DTMF analyzer revision is unavailable in this build");
    }
    const auto audio = read_source(document, directory, record->slice);
    auto report = run_case_dtmf(audio.view(), record->slice, record->options);
    MeasurementComparison comparison(differences);
    compare_dtmf_report(comparison, record->report, report);
    return {std::move(report), comparison.matches(), std::move(current)};
}

DtmfReplayResult replay_case_dtmf(const CaseDocument& document, const fs::path& directory, std::string_view id) {
    return replay_dtmf(document, directory, id, nullptr);
}

RecordedC2paVerification record_case_c2pa(const CaseDocument& document, const fs::path& directory,
    std::string_view source_sha256, std::string id, const C2paVerificationOptions& options) {
    if (id.empty() || std::ranges::find(document.c2pa_verifications, id, &RecordedC2paVerification::id) !=
        document.c2pa_verifications.end()) {
        throw Error(ErrorCode::invalid_argument, "Invalid or duplicate C2PA verification id");
    }
    const auto& source = find_source(document, source_sha256);
    auto resolved = options;
    if (options.sidecar) resolved.sidecar = path_under(directory, *options.sidecar);
    auto result = detail::verify_c2pa_inputs(directory / source.path, resolved, &source, {});

    std::optional<CaseC2paSidecar> sidecar;
    if (options.sidecar) {
        sidecar = CaseC2paSidecar{options.sidecar->lexically_normal(), std::move(result.sidecar_sha256.value())};
    }
    return {std::move(id), source.sha256, std::move(sidecar), options.trusted_roots_pem, std::move(result.provider_version),
        result.status, result.origin, std::move(result.active_manifest), std::move(result.signer)};
}

static C2paReplayResult replay_c2pa(const CaseDocument& document, const fs::path& directory, std::string_view id,
    MeasurementDifferences* differences) {
    const auto record = std::ranges::find(document.c2pa_verifications, id, &RecordedC2paVerification::id);
    if (record == document.c2pa_verifications.end()) throw Error(ErrorCode::invalid_argument, "Unknown C2PA verification");
    const auto& source = find_source(document, record->source_sha256);
    C2paVerificationOptions options{{}, record->trusted_roots_pem};
    std::optional<std::string_view> expected_sha256;
    if (record->sidecar) {
        options.sidecar = path_under(directory, record->sidecar->relative_path);
        expected_sha256 = record->sidecar->sha256;
    }
    auto result = detail::verify_c2pa_inputs(directory / source.path, options, &source, expected_sha256);
    MeasurementComparison comparison(differences);
    comparison.exact("status", record->status, result.status);
    comparison.exact("origin", record->origin, result.origin);
    comparison.exact("active_manifest", record->active_manifest, result.active_manifest);
    comparison.optional("signer", record->signer, result.signer, [](MeasurementComparison& item, const C2paSigner& a, const C2paSigner& b) {
        item.exact("common_name", a.common_name, b.common_name);
        item.exact("issuer", a.issuer, b.issuer);
        item.exact("certificate_serial_number", a.certificate_serial_number, b.certificate_serial_number);
        item.exact("algorithm", a.algorithm, b.algorithm);
        item.exact("signing_time", a.signing_time, b.signing_time);
    });
    return {std::move(result), comparison.matches()};
}

C2paReplayResult replay_case_c2pa(const CaseDocument& document, const fs::path& directory, std::string_view id) {
    return replay_c2pa(document, directory, id, nullptr);
}

namespace {

CaseFileVerification check_replay_file(CaseFileKind kind, std::string_view id, const fs::path& directory,
    const fs::path& recorded_path, const std::string& expected_sha256, std::optional<std::uint64_t> expected_size) {
    CaseFileVerification result{kind, std::string(id), recorded_path, expected_sha256, {}, CaseFileStatus::unreadable, {}};
    try {
        const auto path = kind == CaseFileKind::source ? directory / recorded_path : path_under(directory, recorded_path);
        std::error_code error;
        const auto status = fs::status(path, error);
        if (status.type() == fs::file_type::not_found || error == std::errc::no_such_file_or_directory) {
            result.status = CaseFileStatus::missing;
            result.detail = "File not found";
            return result;
        }
        if (error) throw Error(ErrorCode::io, "Cannot inspect file: " + error.message());
        if (!fs::is_regular_file(status)) throw Error(ErrorCode::io, "Expected a regular file");
        const auto before = fs::last_write_time(path, error);
        if (error) throw Error(ErrorCode::io, "Cannot read file modification time: " + error.message());
        const auto size = fs::file_size(path, error);
        if (error) throw Error(ErrorCode::io, "Cannot determine file size: " + error.message());
        auto digest = sha256(path);
        check_input_source_time(path, before);
        result.actual_sha256 = std::move(digest);
        if (expected_size && size != *expected_size) {
            result.status = CaseFileStatus::mismatch;
            result.detail = "File size differs from the recorded size";
        } else if (*result.actual_sha256 != result.expected_sha256) {
            result.status = CaseFileStatus::mismatch;
            result.detail = "SHA-256 differs from the recorded digest";
        } else {
            result.status = CaseFileStatus::verified;
        }
    } catch (const Error& error) {
        if (error.code() == ErrorCode::cancelled) throw;
        result.detail = error.what();
    }
    return result;
}

CaseReplayReport replay_validated_case(const CaseDocument& document, const fs::path& directory, const ModelStore* model_store,
    const PluginRegistry* plugins) {
    CaseReplayReport report;
    std::set<std::string_view> sources;
    std::set<std::string_view> excerpts;
    std::set<std::string_view> sidecars;
    std::set<std::string_view> processed;
    const auto file_count = document.sources.size() + document.excerpts.size() + document.filtered_excerpts.size()
        + document.processed_excerpts.size()
        + std::ranges::count_if(document.c2pa_verifications, [](const auto& record) { return record.sidecar.has_value(); });
    detail::OperationCounter file_progress(OperationStage::verifying_files, OperationUnit::items, file_count);
    const auto verify = [&](CaseFileKind kind, std::string_view id, const fs::path& path,
                            const std::string& digest, std::optional<std::uint64_t> size = {}) {
        report.files.push_back(check_replay_file(kind, id, directory, path, digest, size));
        file_progress.update(report.files.size(), id);
        return report.files.back().status == CaseFileStatus::verified;
    };
    for (const auto& source : document.sources) {
        if (verify(CaseFileKind::source, source.sha256, source.path, source.sha256, source.byte_size)) sources.insert(source.sha256);
    }
    for (const auto& excerpt : document.excerpts) {
        if (verify(CaseFileKind::excerpt, excerpt.id, excerpt.relative_path, excerpt.sha256, excerpt.byte_size)) excerpts.insert(excerpt.id);
    }
    for (const auto& excerpt : document.filtered_excerpts) {
        verify(CaseFileKind::filtered_excerpt, excerpt.id, excerpt.relative_path, excerpt.sha256);
    }
    for (const auto& excerpt : document.processed_excerpts) {
        if (verify(CaseFileKind::processed_excerpt, excerpt.id, excerpt.relative_path, excerpt.sha256, excerpt.byte_size)) {
            processed.insert(excerpt.id);
        }
    }
    for (const auto& record : document.c2pa_verifications) {
        if (record.sidecar && verify(CaseFileKind::c2pa_sidecar, record.id, record.sidecar->relative_path, record.sidecar->sha256)) {
            sidecars.insert(record.id);
        }
    }
    file_progress.finish(report.files.size());

    const auto source_input = [](bool ready) -> std::optional<ReplayInput> {
        return ready ? std::optional{ReplayInput::source} : std::nullopt;
    };
    const auto select_input = [&](const AnalysisSlice& slice, const std::optional<std::string>& excerpt) -> std::optional<ReplayInput> {
        if (sources.contains(slice.source_sha256)) return ReplayInput::source;
        if (excerpt && excerpts.contains(*excerpt)) return ReplayInput::excerpt;
        return std::nullopt;
    };
    const auto analysis_count = document.excerpts.size() + document.analyses.size() + document.filtered_excerpts.size()
        + document.speech_detections.size() + document.discontinuity_inspections.size() + document.lsb_inspections.size()
        + document.channel_stats.size() + document.enf_analyses.size() + document.dtmf_analyses.size()
        + document.comparisons.size() + document.encoding_inspections.size() + document.c2pa_verifications.size()
        + document.plugin_analyses.size() + document.processed_excerpts.size();
    detail::OperationCounter analysis_progress(OperationStage::replaying_analyses, OperationUnit::items, analysis_count);
    const auto run = [&](std::string_view id, std::string_view analyzer, std::optional<ReplayInput> input, const auto& replay) {
        auto& result = report.analyses.emplace_back(std::string(id), std::string(analyzer), input, CaseReplayStatus::blocked,
            std::nullopt, std::string{}, MeasurementDifferences{});
        if (!input) {
            result.detail = "A required input did not pass file verification";
            analysis_progress.update(report.analyses.size(), id);
            return;
        }
        try {
            result.status = replay(*input, &result.differences) ? CaseReplayStatus::matched : CaseReplayStatus::mismatch;
            if (result.status == CaseReplayStatus::mismatch) result.detail = "Replayed result differs from the recorded result";
        } catch (const Error& error) {
            if (error.code() == ErrorCode::cancelled) throw;
            result.differences.clear();
            result.error = error.code();
            result.detail = error.what();
            result.status = CaseReplayStatus::error;
            if (error.code() == ErrorCode::unsupported) result.status = CaseReplayStatus::unavailable;
            if (error.code() == ErrorCode::integrity) result.status = CaseReplayStatus::blocked;
        } catch (const std::exception& error) {
            result.differences.clear();
            result.detail = error.what();
            result.status = CaseReplayStatus::error;
        }
        analysis_progress.update(report.analyses.size(), id);
    };

    for (const auto& excerpt : document.excerpts) {
        run(excerpt.id, "excerpt_export", source_input(sources.contains(excerpt.slice.source_sha256)), [&](ReplayInput, MeasurementDifferences* differences) {
            return replay_excerpt(document, directory, excerpt.id, differences).matches_recorded;
        });
    }
    const auto run_linked = [&](const auto& records, const auto& replay) {
        for (const auto& record : records) {
            run(record.id, record.analyzer.id, select_input(record.slice, record.excerpt_id), [&](ReplayInput input, MeasurementDifferences* differences) {
                return replay(document, directory, record.id, input, differences).matches_recorded;
            });
        }
    };
    run_linked(document.analyses, replay_analysis);
    run_linked(document.filtered_excerpts, replay_filtered_excerpt);
    run_linked(document.speech_detections, [&](const CaseDocument& saved, const fs::path& root, std::string_view id,
        ReplayInput input, MeasurementDifferences* differences) {
        if (!model_store) throw Error(ErrorCode::unsupported, "Speech detection replay requires a local model store");
        return replay_speech_detection(saved, root, *model_store, id, input, detail::operation_stop_token(), differences);
    });

    const auto run_from_sources = [&](const auto& records, const auto& replay, const auto& ready) {
        for (const auto& record : records) {
            run(record.id, record.analyzer.id, source_input(ready(record)), [&](ReplayInput, MeasurementDifferences* differences) {
                return replay(document, directory, record.id, differences).matches_recorded;
            });
        }
    };
    const auto one_source = [&](const auto& record) { return sources.contains(record.source_sha256); };
    const auto selected_source = [&](const auto& record) { return sources.contains(record.slice.source_sha256); };
    run_from_sources(document.discontinuity_inspections, replay_discontinuities, one_source);
    run_from_sources(document.lsb_inspections, replay_lsb_inspection, one_source);
    run_from_sources(document.channel_stats, replay_channel_stats, one_source);
    run_from_sources(document.enf_analyses, replay_enf, selected_source);
    run_from_sources(document.dtmf_analyses, replay_dtmf, selected_source);
    run_from_sources(document.comparisons, replay_comparison, [&](const RecordedComparison& record) {
        return sources.contains(record.reference.source_sha256) && sources.contains(record.compared.source_sha256);
    });
    run_from_sources(document.encoding_inspections, replay_encoding_inspection, [&](const RecordedEncodingInspection& record) {
        return one_source(record) && (!record.reference_sha256 || sources.contains(*record.reference_sha256));
    });
    for (const auto& record : document.c2pa_verifications) {
        const bool ready = one_source(record) && (!record.sidecar || sidecars.contains(record.id));
        run(record.id, "c2pa", source_input(ready), [&](ReplayInput, MeasurementDifferences* differences) {
            const auto replay = replay_c2pa(document, directory, record.id, differences);
            if (replay.verification.status == ProvenanceStatus::unavailable) {
                const auto& diagnostics = replay.verification.diagnostics;
                throw Error(ErrorCode::unsupported, diagnostics.empty() ? "C2PA verification unavailable" : diagnostics.front());
            }
            return replay.matches_recorded;
        });
    }
    const auto references_ready = [&](const std::optional<PluginReference>& reference) {
        return !reference || sources.contains(reference->source_sha256);
    };
    for (const auto& record : document.plugin_analyses) {
        const bool ready = sources.contains(record.slice.source_sha256) && references_ready(record.reference);
        run(record.id, record.analyzer.id, source_input(ready), [&](ReplayInput, MeasurementDifferences* differences) {
            if (!plugins) throw Error(ErrorCode::unsupported, "Plugin replay requires the installed plugins");
            return replay_plugin(document, directory, *plugins, record.id, differences).matches_recorded;
        });
    }
    for (const auto& record : document.processed_excerpts) {
        const bool ready = sources.contains(record.slice.source_sha256) && processed.contains(record.id)
            && std::ranges::all_of(record.chain, [&](const ProcessingStep& step) { return references_ready(step.reference); });
        run(record.id, record.analyzer.id, source_input(ready), [&](ReplayInput, MeasurementDifferences* differences) {
            if (!plugins) throw Error(ErrorCode::unsupported, "Processed excerpt replay requires the installed plugins");
            return replay_processed_excerpt(document, directory, *plugins, record.id, differences).matches_recorded;
        });
    }
    analysis_progress.finish(report.analyses.size());
    report.matches_recorded = std::ranges::all_of(report.files, [](const auto& file) { return file.status == CaseFileStatus::verified; }) &&
        std::ranges::all_of(report.analyses, [](const auto& result) { return result.status == CaseReplayStatus::matched; });
    return report;
}

} // namespace

CaseReplayReport replay_case(const CaseDocument& document, const fs::path& directory, const ModelStore* model_store) {
    detail::validate_case(document);
    return replay_validated_case(document, directory, model_store, nullptr);
}

CaseReplayReport replay_case(const CaseDocument& document, const fs::path& directory, const ModelStore* model_store,
    const PluginRegistry* plugins) {
    detail::validate_case(document);
    return replay_validated_case(document, directory, model_store, plugins);
}

CaseReplayReport replay_case(const fs::path& manifest, const ModelStore* model_store) {
    return replay_validated_case(load_case(manifest), manifest.parent_path(), model_store, nullptr);
}

} // namespace cy::audio
