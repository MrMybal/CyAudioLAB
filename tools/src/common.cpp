#include "common.hpp"

#include <cydsp/core/Version.h>
#include <cydsp/processors/RealFft.h>

#include <algorithm>
#include <cstdio>
#include <numbers>
#include <numeric>

namespace cy::audio::tools {

BasicPlugin::BasicPlugin(PluginDescriptor descriptor) : descriptor_(std::move(descriptor)) {
    if (descriptor_.publisher.empty()) descriptor_.publisher = publisher;
}

PluginParameter number(std::string id, std::string label, std::string unit, double minimum, double maximum,
    double default_value, std::string help) {
    PluginParameter parameter;
    parameter.id = std::move(id);
    parameter.label = std::move(label);
    parameter.unit = std::move(unit);
    parameter.help = std::move(help);
    parameter.kind = ParameterKind::number;
    parameter.minimum = minimum;
    parameter.maximum = maximum;
    parameter.default_number = default_value;
    return parameter;
}

PluginParameter integer(std::string id, std::string label, std::string unit, double minimum, double maximum,
    double default_value, std::string help) {
    auto parameter = number(std::move(id), std::move(label), std::move(unit), minimum, maximum, default_value, std::move(help));
    parameter.kind = ParameterKind::integer;
    return parameter;
}

PluginParameter boolean(std::string id, std::string label, bool default_value, std::string help) {
    auto parameter = number(std::move(id), std::move(label), {}, 0, 1, default_value ? 1 : 0, std::move(help));
    parameter.kind = ParameterKind::boolean;
    return parameter;
}

PluginParameter choice(std::string id, std::string label, std::vector<PluginChoice> choices, std::string default_choice,
    std::string help) {
    PluginParameter parameter;
    parameter.id = std::move(id);
    parameter.label = std::move(label);
    parameter.help = std::move(help);
    parameter.kind = ParameterKind::choice;
    parameter.choices = std::move(choices);
    parameter.default_choice = std::move(default_choice);
    return parameter;
}

void fail(ErrorCode code, const std::string& message) {
    throw Error(code, message);
}

void check(cydsp::Status status, std::string_view operation) {
    if (status == cydsp::Status::ok) return;
    fail(ErrorCode::format, std::string(operation) + " failed (CyDSP status " + std::to_string(static_cast<int>(status)) + ")");
}

std::vector<float> mono(AudioView audio) {
    const auto channels = static_cast<std::size_t>(std::max(audio.channels, 1));
    const auto frames = audio.frame_count();
    std::vector<float> result(frames);
    if (channels == 1) {
        std::copy_n(audio.interleaved.begin(), frames, result.begin());
        return result;
    }
    for (std::size_t frame = 0; frame < frames; ++frame) {
        double sum = 0;
        for (std::size_t channel = 0; channel < channels; ++channel) sum += audio.interleaved[frame * channels + channel];
        result[frame] = static_cast<float>(sum / static_cast<double>(channels));
    }
    return result;
}

std::vector<std::vector<float>> planar(AudioView audio) {
    const auto channels = static_cast<std::size_t>(std::max(audio.channels, 1));
    const auto frames = audio.frame_count();
    std::vector<std::vector<float>> result(channels, std::vector<float>(frames));
    for (std::size_t frame = 0; frame < frames; ++frame) {
        for (std::size_t channel = 0; channel < channels; ++channel) {
            result[channel][frame] = audio.interleaved[frame * channels + channel];
        }
    }
    return result;
}

AudioBuffer mono_buffer(std::vector<float> samples, int sample_rate) {
    for (auto& sample : samples) {
        if (!std::isfinite(sample)) sample = 0;
    }
    return {std::move(samples), sample_rate, 1};
}

std::uint64_t frames_for(double value, int sample_rate) {
    const auto frames = std::llround(std::max(value, 0.0) * sample_rate);
    return static_cast<std::uint64_t>(std::max<long long>(frames, 1));
}

double amplitude_db(double amplitude, double floor_db) {
    const auto value = std::abs(amplitude);
    return value > 0 ? std::max(20 * std::log10(value), floor_db) : floor_db;
}

double power_db(double power, double floor_db) {
    return power > 0 ? std::max(10 * std::log10(power), floor_db) : floor_db;
}

double percentile(std::vector<double> values, double fraction) {
    std::erase_if(values, [](double value) { return !std::isfinite(value); });
    if (values.empty()) return std::numeric_limits<double>::quiet_NaN();
    fraction = std::clamp(fraction, 0.0, 1.0);
    const auto position = fraction * static_cast<double>(values.size() - 1);
    const auto lower = static_cast<std::size_t>(std::floor(position));
    const auto upper = std::min(lower + 1, values.size() - 1);
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(lower), values.end());
    const auto low = values[lower];
    if (upper == lower) return low;
    const auto high = *std::min_element(values.begin() + static_cast<std::ptrdiff_t>(lower) + 1, values.end());
    return low + (high - low) * (position - static_cast<double>(lower));
}

double median(std::vector<double> values) {
    return percentile(std::move(values), 0.5);
}

std::string format_number(double value, int decimals) {
    if (!std::isfinite(value)) return "n/a";
    char text[64];
    std::snprintf(text, sizeof text, "%.*f", decimals, value);
    return text;
}

std::string format_seconds(std::uint64_t frame, int sample_rate) {
    const auto total = seconds(frame, sample_rate);
    const auto minutes = static_cast<long long>(total / 60);
    char text[64];
    std::snprintf(text, sizeof text, "%lld:%06.3f", minutes, total - static_cast<double>(minutes) * 60);
    return text;
}

std::vector<float> hann(std::size_t size, bool periodic) {
    std::vector<float> window(size);
    const auto divisor = static_cast<double>(periodic ? size : std::max<std::size_t>(size, 2) - 1);
    for (std::size_t i = 0; i < size; ++i) {
        window[i] = static_cast<float>(0.5 - 0.5 * std::cos(2 * std::numbers::pi * static_cast<double>(i) / divisor));
    }
    return window;
}

struct Fft::State {
    cydsp::RealFft<float> fft;
};

Fft::Fft(std::size_t size) : state_(std::make_unique<State>()), size_(size) {
    if (size < 2 || !cydsp::isPowerOfTwo(size)) fail(ErrorCode::invalid_argument, "FFT size must be a power of two");
    check(state_->fft.prepare(size), "FFT preparation");
}

Fft::~Fft() = default;
Fft::Fft(Fft&&) noexcept = default;
Fft& Fft::operator=(Fft&&) noexcept = default;

void Fft::forward(std::span<const float> samples, std::span<std::complex<float>> bins) {
    check(state_->fft.forward(samples, bins), "FFT");
}

void Fft::inverse(std::span<const std::complex<float>> bins, std::span<float> samples) {
    std::vector<std::complex<float>> copy(bins.begin(), bins.end());
    copy.front().imag(0);
    copy.back().imag(0);
    check(state_->fft.inverse(copy, samples), "Inverse FFT");
}

std::size_t next_power_of_two(std::size_t value) {
    std::size_t result = 1;
    while (result < value) result <<= 1;
    return result;
}

PowerFrames power_frames(std::span<const float> samples, int sample_rate, std::size_t fft_size, std::size_t hop,
    PluginContext& context) {
    PowerFrames result;
    result.fft = fft_size;
    result.hop = std::max<std::size_t>(hop, 1);
    result.bins = fft_size / 2 + 1;
    result.sample_rate = sample_rate;
    if (samples.size() < fft_size) return result;
    result.frames = 1 + (samples.size() - fft_size) / result.hop;
    result.power.resize(result.frames * result.bins);
    Fft fft(fft_size);
    const auto window = hann(fft_size, false);
    const auto energy = std::accumulate(window.begin(), window.end(), 0.0, [](double sum, float value) { return sum + value * value; });
    std::vector<float> frame(fft_size);
    std::vector<std::complex<float>> bins(result.bins);
    for (std::size_t index = 0; index < result.frames; ++index) {
        if (index % 64 == 0) {
            context.check();
            context.progress(static_cast<double>(index) / static_cast<double>(result.frames));
        }
        const auto* first = samples.data() + index * result.hop;
        for (std::size_t i = 0; i < fft_size; ++i) frame[i] = first[i] * window[i];
        fft.forward(frame, bins);
        auto* row = result.power.data() + index * result.bins;
        for (std::size_t bin = 0; bin < result.bins; ++bin) row[bin] = static_cast<float>(std::norm(bins[bin]) / energy);
    }
    return result;
}

void stft_edit(std::vector<float>& samples, std::size_t fft_size, std::size_t hop, const SpectralEdit& edit,
    PluginContext& context) {
    if (samples.empty()) return;
    if (hop == 0 || hop > fft_size / 2) fail(ErrorCode::invalid_argument, "STFT hop must not exceed half the FFT size");
    Fft fft(fft_size);
    const auto window = hann(fft_size, true);
    const auto count = samples.size();
    std::vector<double> output(count, 0.0);
    std::vector<double> norm(count, 0.0);
    std::vector<float> frame(fft_size);
    std::vector<std::complex<float>> bins(fft.bins());
    const auto half = static_cast<std::int64_t>(fft_size / 2);
    const auto frames = (count + hop - 1) / hop + 1;
    for (std::size_t index = 0; index < frames; ++index) {
        if (index % 64 == 0) {
            context.check();
            context.progress(static_cast<double>(index) / static_cast<double>(frames));
        }
        const auto centre = static_cast<std::int64_t>(index * hop);
        const auto start = centre - half;
        for (std::size_t i = 0; i < fft_size; ++i) {
            const auto position = start + static_cast<std::int64_t>(i);
            frame[i] = position >= 0 && position < static_cast<std::int64_t>(count)
                ? samples[static_cast<std::size_t>(position)] * window[i] : 0.0F;
        }
        fft.forward(frame, bins);
        edit(index, static_cast<std::uint64_t>(centre), bins);
        fft.inverse(bins, frame);
        for (std::size_t i = 0; i < fft_size; ++i) {
            const auto position = start + static_cast<std::int64_t>(i);
            if (position < 0 || position >= static_cast<std::int64_t>(count)) continue;
            output[static_cast<std::size_t>(position)] += static_cast<double>(frame[i]) * window[i];
            norm[static_cast<std::size_t>(position)] += static_cast<double>(window[i]) * window[i];
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        samples[i] = norm[i] > 1e-9 ? static_cast<float>(output[i] / norm[i]) : samples[i];
    }
}

cydsp::ProcessSpec spec(int sample_rate, std::size_t channels, std::size_t block_frames) {
    return {static_cast<double>(sample_rate), block_frames, std::max<std::size_t>(channels, 1)};
}

std::vector<std::vector<float>> run_blocks(const std::vector<std::vector<float>>& input, std::size_t block_frames,
    std::size_t latency, const BlockProcess& process, PluginContext& context) {
    const auto channels = input.size();
    const auto frames = channels ? input.front().size() : 0;
    std::vector<std::vector<float>> output(channels, std::vector<float>(frames));
    if (!frames) return output;
    std::vector<std::vector<float>> in(channels, std::vector<float>(block_frames));
    std::vector<std::vector<float>> out(channels, std::vector<float>(block_frames));
    std::vector<const float*> in_pointers(channels);
    std::vector<float*> out_pointers(channels);
    for (std::size_t channel = 0; channel < channels; ++channel) {
        in_pointers[channel] = in[channel].data();
        out_pointers[channel] = out[channel].data();
    }
    const auto total = frames + latency;
    std::size_t written = 0;
    for (std::size_t position = 0; position < total; position += block_frames) {
        if ((position / block_frames) % 32 == 0) {
            context.check();
            context.progress(static_cast<double>(position) / static_cast<double>(total));
        }
        const auto length = std::min(block_frames, total - position);
        for (std::size_t channel = 0; channel < channels; ++channel) {
            for (std::size_t i = 0; i < length; ++i) {
                const auto source = position + i;
                in[channel][i] = source < frames ? input[channel][source] : 0.0F;
            }
        }
        const cydsp::AudioBlock<const float> block_in(in_pointers.data(), channels, length);
        const cydsp::AudioBlock<float> block_out(out_pointers.data(), channels, length);
        check(process(block_in, block_out), "Processing");
        for (std::size_t i = 0; i < length; ++i) {
            const auto produced = position + i;
            if (produced < latency) continue;
            const auto target = produced - latency;
            if (target >= frames) break;
            for (std::size_t channel = 0; channel < channels; ++channel) {
                const auto value = out[channel][i];
                output[channel][target] = std::isfinite(value) ? value : 0.0F;
            }
            written = target + 1;
        }
    }
    static_cast<void>(written);
    return output;
}

Alignment align(std::span<const float> a, std::span<const float> b, std::size_t max_lag, PluginContext& context) {
    Alignment best;
    if (a.empty() || b.empty()) return best;
    const auto length = std::max(a.size(), b.size());
    const auto size = next_power_of_two(length + max_lag + 1) * 2;
    Fft fft(size);
    std::vector<float> first(size, 0.0F);
    std::vector<float> second(size, 0.0F);
    std::copy(a.begin(), a.end(), first.begin());
    std::copy(b.begin(), b.end(), second.begin());
    std::vector<std::complex<float>> fa(fft.bins());
    std::vector<std::complex<float>> fb(fft.bins());
    fft.forward(first, fa);
    fft.forward(second, fb);
    context.check();
    for (std::size_t i = 0; i < fa.size(); ++i) fa[i] = std::conj(fa[i]) * fb[i];
    std::vector<float> correlation(size);
    fft.inverse(fa, correlation);
    double energy_a = 0;
    double energy_b = 0;
    for (const auto value : a) energy_a += static_cast<double>(value) * value;
    for (const auto value : b) energy_b += static_cast<double>(value) * value;
    const auto scale = std::sqrt(energy_a * energy_b);
    if (scale <= 0) return best;
    // correlation[k] = sum a[n] b[n + k]; negative lags wrap to the end.
    const auto limit = static_cast<std::int64_t>(max_lag);
    for (std::int64_t lag = -limit; lag <= limit; ++lag) {
        const auto index = lag >= 0 ? static_cast<std::size_t>(lag) : size - static_cast<std::size_t>(-lag);
        const auto value = static_cast<double>(correlation[index]) / scale;
        if (std::abs(value) > std::abs(best.correlation)) best = {lag, value};
    }
    return best;
}

std::string_view toolkit_version() noexcept {
    return "1.0.0";
}

std::string_view dsp_version() noexcept {
    static const std::string version = std::to_string(cydsp::versionMajor) + "." + std::to_string(cydsp::versionMinor) + "."
        + std::to_string(cydsp::versionPatch);
    return version;
}

} // namespace cy::audio::tools
