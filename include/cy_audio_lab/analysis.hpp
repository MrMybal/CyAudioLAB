#pragma once

#include <cy_audio_lab/audio.hpp>

#include <string_view>

namespace cy::audio {

struct FrameRange {
    std::uint64_t begin{};
    std::uint64_t end{}; // Exclusive.
};

struct FrequencyBand {
    double low_hz{};
    double high_hz{};
};

enum class ChannelMode { single, average, difference };

struct ChannelSelection {
    ChannelMode mode{ChannelMode::single};
    int channel{};
    int other_channel{1};
};

struct Selection {
    std::optional<FrameRange> frames;
    ChannelSelection channel;
};

struct WaveformPoint {
    FrameRange frames;
    float min{};
    float max{};
    double rms{};
};

struct SignalStats {
    std::uint64_t frames{};
    double peak{};
    double rms{};
    double dc_offset{};
    std::uint64_t full_scale_samples{};
};

enum class Window { rectangular, hann, hamming, blackman };
enum class SpectralScale { amplitude, power_density };

struct FourierOptions {
    std::size_t window_size{2048};
    std::size_t hop_size{512};
    Window window{Window::hann};
    SpectralScale scale{SpectralScale::amplitude};

    bool operator==(const FourierOptions&) const = default;
};

struct Spectrum {
    double bin_width_hz{};
    SpectralScale scale{};
    std::vector<double> bins; // Linear peak amplitude or full-scale squared per Hz.
};

struct Spectrogram {
    double bin_width_hz{};
    SpectralScale scale{};
    FourierOptions settings;
    std::size_t bins_per_frame{};
    std::vector<std::uint64_t> window_start_frames;
    std::vector<float> bins; // Row-major [time window][frequency bin].
};

struct SpectralPeak {
    double frequency_hz{};
    double value{};
};

enum class FindingKind { silence, full_scale, level_jump, spectral_change, persistent_tone };

struct Finding {
    FindingKind kind{};
    FrameRange frames;
    std::optional<FrequencyBand> band;
    double measurement{};
    std::string_view unit() const noexcept {
        switch (kind) {
        case FindingKind::silence: return "dBFS RMS";
        case FindingKind::full_scale: return "FS peak";
        case FindingKind::level_jump: return "dB RMS change";
        case FindingKind::spectral_change: return "dB band-energy change";
        case FindingKind::persistent_tone: return "dB peak/local floor";
        }
        return {};
    }
};

struct ScanOptions {
    double silence_dbfs{-65};
    double minimum_silence_seconds{0.2};
    double full_scale_threshold{0.999};
    std::size_t minimum_full_scale_frames{3};
    double level_jump_db{24};
    double spectral_change_db{24};
    double tone_prominence_db{20};
    double minimum_tone_seconds{0.2};
    double scan_window_seconds{0.05};
    double minimum_tone_hz{30};
};

struct DiscontinuityOptions {
    DecodeOptions decode;
    double timestamp_tolerance_seconds{0.01};
    double signal_window_seconds{0.025};
    double level_change_db{12};
    double high_frequency_change_db{12};
    double channel_correlation_change{0.55};
    double sample_jump_ratio{12};
    double minimum_sample_jump{0.06};
    double minimum_signal_dbfs{-60};
};

struct TimestampDiscontinuity {
    double expected_seconds{};
    double observed_seconds{};
    double delta_seconds{}; // Positive means a gap, negative an overlap or a backward jump.
};

enum class SignalChangeKind { level, high_frequency_balance, channel_correlation, sample_jump };

struct SignalChange {
    SignalChangeKind kind{};
    int channel{};
    std::optional<int> other_channel;
    // Level uses dBFS, high-frequency balance uses dB and correlation is dimensionless.
    // For a sample jump the values are the local RMS step and the observed peak step, in full-scale units.
    double before{};
    double after{};
};

struct SignalDiscontinuity {
    std::uint64_t estimated_frame{};
    FrameRange context;
    std::vector<SignalChange> changes;
};

struct Discontinuity {
    std::uint64_t frame{}; // Decoded frame index, even when the media timeline has a gap.
    std::optional<TimestampDiscontinuity> timestamp;
    std::optional<SignalDiscontinuity> signal;
};

struct DiscontinuityReport {
    DecodeResult source;
    std::uint64_t decoded_blocks{};
    std::uint64_t timestamped_blocks{};
    std::uint64_t timestamp_comparisons{};
    std::vector<Discontinuity> events;
};

struct ComparisonOptions {
    ChannelSelection reference_channel{ChannelMode::average};
    ChannelSelection compared_channel{ChannelMode::average};
    int analysis_sample_rate{8000};
    double minimum_correlation{0.90};
    double minimum_match_seconds{0.20};
    double minimum_change_seconds{0.10};
};

struct AlignedAudioSpan {
    FrameRange reference;
    FrameRange compared;
    double correlation{}; // Absolute normalized correlation of the match's anchor.
};

enum class ComparisonChangeKind { missing, added, repeated };

struct ComparisonChange {
    ComparisonChangeKind kind{};
    std::optional<FrameRange> reference;
    std::optional<FrameRange> compared;
    std::optional<double> correlation; // Present for repetitions.
};

struct ComparisonReport {
    int reference_sample_rate{};
    int compared_sample_rate{};
    std::optional<double> initial_offset_seconds; // Compared time minus reference time at the first match.
    std::vector<AlignedAudioSpan> aligned;
    std::vector<ComparisonChange> changes;
};

struct DtmfOptions {
    double window_seconds{0.02};
    std::size_t minimum_consecutive_windows{2};
    double minimum_mean_power{1e-9};
    double minimum_pair_energy_fraction{0.62};
    double minimum_group_power_ratio{0.16};
    double minimum_peak_dominance_ratio{2};
};

struct DtmfEvent {
    char symbol{};
    FrameRange frames;
    double pair_energy_fraction{};
};

struct EnfOptions {
    double nominal_hz{50};
    double search_radius_hz{1};
    double window_seconds{5};
    double hop_seconds{1};
    double minimum_prominence_db{8};
};

struct EnfPoint {
    std::uint64_t center_frame{};
    std::optional<double> frequency_hz;
    double prominence_db{};
};

struct EnfMatch {
    std::size_t reference_offset{};
    std::size_t matched_points{};
    double correlation{};
};

[[nodiscard]] CYAUDIOLAB_API AudioBuffer select_audio(AudioView audio, const Selection& selection = {});
[[nodiscard]] CYAUDIOLAB_API AudioBuffer listen_band(AudioView audio, FrequencyBand band,
    const Selection& selection = {});
[[nodiscard]] CYAUDIOLAB_API std::vector<WaveformPoint> waveform(AudioView audio,
    std::size_t max_points, const Selection& selection = {});
[[nodiscard]] CYAUDIOLAB_API SignalStats measure(AudioView audio, const Selection& selection = {},
    double full_scale_threshold = 0.999);
[[nodiscard]] CYAUDIOLAB_API Spectrogram spectrogram(AudioView audio,
    const FourierOptions& options = {}, const Selection& selection = {});
[[nodiscard]] CYAUDIOLAB_API Spectrum spectrum(AudioView audio,
    const FourierOptions& options = {}, const Selection& selection = {});
[[nodiscard]] CYAUDIOLAB_API std::vector<SpectralPeak> spectral_peaks(const Spectrum& spectrum,
    std::size_t max_peaks, std::optional<FrequencyBand> band = {});
[[nodiscard]] CYAUDIOLAB_API std::vector<Finding> scan(AudioView audio,
    const ScanOptions& options = {}, const Selection& selection = {});
[[nodiscard]] CYAUDIOLAB_API DiscontinuityReport inspect_discontinuities(const std::filesystem::path& file,
    const DiscontinuityOptions& options = {});
// Frame ranges are on each input's own decoded timeline. An empty alignment is inconclusive.
[[nodiscard]] CYAUDIOLAB_API ComparisonReport compare_recordings(AudioView reference, AudioView compared,
    const ComparisonOptions& options = {});
[[nodiscard]] CYAUDIOLAB_API ComparisonReport compare_recordings(const std::filesystem::path& reference,
    const std::filesystem::path& compared, const ComparisonOptions& options = {},
    const DecodeOptions& reference_decode = {}, const DecodeOptions& compared_decode = {});
[[nodiscard]] CYAUDIOLAB_API std::vector<DtmfEvent> detect_dtmf(AudioView audio,
    const Selection& selection = {});
[[nodiscard]] CYAUDIOLAB_API std::vector<EnfPoint> trace_enf(AudioView audio,
    const EnfOptions& options = {}, const Selection& selection = {});
// Reference and trace must have the same cadence. Returns the strongest positive-shift fit.
[[nodiscard]] CYAUDIOLAB_API std::optional<EnfMatch> match_enf(std::span<const EnfPoint> trace,
    std::span<const std::optional<double>> reference_hz, std::size_t minimum_points = 10);
[[nodiscard]] CYAUDIOLAB_API double spectral_db(double value, SpectralScale scale,
    double floor_db = -160);

} // namespace cy::audio
