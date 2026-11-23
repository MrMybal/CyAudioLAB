#pragma once

// Shared helpers of the built-in plugins. Everything here is deterministic and allocation-tolerant:
// plugins run outside the audio callback, on decoded evidence.

#include <cy_audio_lab/plugin.hpp>

#include <cydsp/core/AudioBlock.h>
#include <cydsp/core/Types.h>

#include <cmath>
#include <complex>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace cy::audio::tools {

inline constexpr const char* publisher = "CyAudioLab";

// A plugin with a fixed descriptor. Derive and override analyze() or process().
class BasicPlugin : public Plugin {
public:
    explicit BasicPlugin(PluginDescriptor descriptor);
    [[nodiscard]] const PluginDescriptor& descriptor() const noexcept override { return descriptor_; }

private:
    PluginDescriptor descriptor_;
};

// Parameter declarations.
[[nodiscard]] PluginParameter number(std::string id, std::string label, std::string unit, double minimum,
    double maximum, double default_value, std::string help = {});
[[nodiscard]] PluginParameter integer(std::string id, std::string label, std::string unit, double minimum,
    double maximum, double default_value, std::string help = {});
[[nodiscard]] PluginParameter boolean(std::string id, std::string label, bool default_value, std::string help = {});
[[nodiscard]] PluginParameter choice(std::string id, std::string label, std::vector<PluginChoice> choices,
    std::string default_choice, std::string help = {});

// Errors.
[[noreturn]] void fail(ErrorCode code, const std::string& message);
// Throws Error(format) with the CyDSP status when status is not ok.
void check(cydsp::Status status, std::string_view operation);

// Audio helpers.
[[nodiscard]] std::vector<float> mono(AudioView audio);                     // Channel average.
[[nodiscard]] std::vector<std::vector<float>> planar(AudioView audio);      // One vector per channel.
[[nodiscard]] AudioBuffer mono_buffer(std::vector<float> samples, int sample_rate);
[[nodiscard]] inline double seconds(std::uint64_t frames, int sample_rate) {
    return sample_rate > 0 ? static_cast<double>(frames) / sample_rate : 0.0;
}
[[nodiscard]] std::uint64_t frames_for(double seconds, int sample_rate); // Rounded, at least 1.
[[nodiscard]] double amplitude_db(double amplitude, double floor_db = -200);
[[nodiscard]] double power_db(double power, double floor_db = -200);
[[nodiscard]] double percentile(std::vector<double> values, double fraction); // fraction in [0, 1].
[[nodiscard]] double median(std::vector<double> values);
[[nodiscard]] std::string format_number(double value, int decimals = 2);
[[nodiscard]] std::string format_seconds(std::uint64_t frame, int sample_rate); // "m:ss.mmm"

// Hann window, periodic (for overlap-add) or symmetric.
[[nodiscard]] std::vector<float> hann(std::size_t size, bool periodic = true);

// Real FFT backed by CyDSP. size must be a power of two.
class Fft {
public:
    explicit Fft(std::size_t size);
    ~Fft();
    Fft(Fft&&) noexcept;
    Fft& operator=(Fft&&) noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] std::size_t bins() const noexcept { return size_ / 2 + 1; }
    void forward(std::span<const float> samples, std::span<std::complex<float>> bins);
    void inverse(std::span<const std::complex<float>> bins, std::span<float> samples); // Scaled by 1/size.

private:
    struct State;
    std::unique_ptr<State> state_;
    std::size_t size_{};
};

[[nodiscard]] std::size_t next_power_of_two(std::size_t value);

// Power spectrogram of frames starting at k * hop (no padding). Row-major [frame][bin], |X|^2 of the
// windowed frame divided by the window energy, so a full-scale sine reads about 0.5 * size / 2 per bin pair.
struct PowerFrames {
    std::size_t fft{};
    std::size_t hop{};
    std::size_t bins{};
    std::size_t frames{};
    int sample_rate{};
    std::vector<float> power;
    [[nodiscard]] std::span<const float> frame(std::size_t index) const {
        return std::span(power).subspan(index * bins, bins);
    }
    [[nodiscard]] double bin_hz() const { return static_cast<double>(sample_rate) / static_cast<double>(fft); }
    // Input sample at the centre of a frame, relative to the analysed samples.
    [[nodiscard]] std::uint64_t centre(std::size_t index) const { return index * hop + fft / 2; }
};
[[nodiscard]] PowerFrames power_frames(std::span<const float> samples, int sample_rate, std::size_t fft,
    std::size_t hop, PluginContext& context);

// Short-time Fourier editing with exact reconstruction: frames centred at k * hop, periodic Hann analysis and
// synthesis windows, normalised by the summed squared window at every sample. An edit that leaves the bins
// unchanged returns the input. centre is the analysed sample at the middle of the frame.
using SpectralEdit = std::function<void(std::size_t frame, std::uint64_t centre, std::span<std::complex<float>> bins)>;
void stft_edit(std::vector<float>& samples, std::size_t fft, std::size_t hop, const SpectralEdit& edit,
    PluginContext& context);

// Runs a CyDSP processor over planar audio, block by block, and removes its latency.
// process(input, output) must call the processor once for the given blocks.
using BlockProcess = std::function<cydsp::Status(cydsp::AudioBlock<const float>, cydsp::AudioBlock<float>)>;
[[nodiscard]] std::vector<std::vector<float>> run_blocks(const std::vector<std::vector<float>>& input,
    std::size_t block_frames, std::size_t latency, const BlockProcess& process, PluginContext& context);
[[nodiscard]] cydsp::ProcessSpec spec(int sample_rate, std::size_t channels, std::size_t block_frames = 1024);

// Normalised cross-correlation lag of b against a (b[n + lag] ~ a[n]) found with FFTs, within +/- max_lag.
struct Alignment {
    std::int64_t lag{};
    double correlation{};
};
[[nodiscard]] Alignment align(std::span<const float> a, std::span<const float> b, std::size_t max_lag,
    PluginContext& context);

} // namespace cy::audio::tools
