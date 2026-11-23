#include "listening.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace cy::audio::desktop {
namespace {

using Complex = std::complex<float>;
constexpr std::size_t window_size = 1024;
constexpr std::size_t hop = window_size / 4;
constexpr std::size_t bins = window_size / 2 + 1;

// In-place iterative radix-2 FFT. inverse=true computes the unscaled inverse transform.
void fft(std::vector<Complex>& data, bool inverse) {
    const auto n = data.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        auto bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(data[i], data[j]);
    }
    for (std::size_t length = 2; length <= n; length <<= 1) {
        const auto angle = 2 * std::numbers::pi_v<float> / static_cast<float>(length) * (inverse ? 1.0F : -1.0F);
        const Complex step(std::cos(angle), std::sin(angle));
        for (std::size_t start = 0; start < n; start += length) {
            Complex w(1, 0);
            for (std::size_t k = 0; k < length / 2; ++k) {
                const auto even = data[start + k];
                const auto odd = data[start + k + length / 2] * w;
                data[start + k] = even + odd;
                data[start + k + length / 2] = even - odd;
                w *= step;
            }
        }
    }
}

std::vector<float> hann() {
    std::vector<float> window(window_size);
    for (std::size_t i = 0; i < window_size; ++i) {
        window[i] = 0.5F - 0.5F * std::cos(2 * std::numbers::pi_v<float> * static_cast<float>(i) / window_size);
    }
    return window;
}

void analyse(const std::vector<float>& samples, std::size_t start, const std::vector<float>& window, std::vector<Complex>& spectrum) {
    spectrum.assign(window_size, {});
    for (std::size_t i = 0; i < window_size && start + i < samples.size(); ++i) spectrum[i] = samples[start + i] * window[i];
    fft(spectrum, false);
}

} // namespace

void reduce_noise(std::vector<float>& samples, float strength) {
    if (samples.size() < window_size * 2) return;
    strength = std::clamp(strength, 0.0F, 1.0F);
    const auto window = hann();
    const auto frames = (samples.size() + hop - 1) / hop;
    // Noise profile: average magnitude of the quietest tenth of the frames.
    std::vector<std::pair<float, std::size_t>> energy(frames);
    for (std::size_t f = 0; f < frames; ++f) {
        float sum = 0;
        const auto start = f * hop;
        for (std::size_t i = 0; i < window_size && start + i < samples.size(); ++i) sum += samples[start + i] * samples[start + i];
        energy[f] = {sum, f};
    }
    const auto quiet = std::max<std::size_t>(1, frames / 10);
    std::ranges::nth_element(energy, energy.begin() + static_cast<std::ptrdiff_t>(quiet - 1));
    std::vector<float> noise(bins, 0);
    std::vector<Complex> spectrum;
    for (std::size_t q = 0; q < quiet; ++q) {
        analyse(samples, energy[q].second * hop, window, spectrum);
        for (std::size_t b = 0; b < bins; ++b) noise[b] += std::abs(spectrum[b]);
    }
    for (auto& value : noise) value = value / static_cast<float>(quiet) * (1.0F + strength); // Over-subtraction.
    // Weighted overlap-add: Hann analysis and synthesis at 75 % overlap sum to a constant 1.5.
    std::vector<float> output(samples.size() + window_size, 0);
    std::vector<float> previous(bins, 1);
    constexpr float floor = 0.08F;
    for (std::size_t f = 0; f < frames; ++f) {
        const auto start = f * hop;
        analyse(samples, start, window, spectrum);
        for (std::size_t b = 0; b < bins; ++b) {
            const auto magnitude = std::abs(spectrum[b]);
            auto gain = magnitude > 0 ? std::max(floor, 1.0F - strength * noise[b] / magnitude) : floor;
            gain = 0.6F * gain + 0.4F * previous[b]; // Light smoothing in time against musical noise.
            previous[b] = gain;
            spectrum[b] *= gain;
            if (b && b < window_size / 2) spectrum[window_size - b] = std::conj(spectrum[b]);
        }
        fft(spectrum, true);
        for (std::size_t i = 0; i < window_size; ++i) {
            output[start + i] += spectrum[i].real() / static_cast<float>(window_size) * window[i] / 1.5F;
        }
    }
    // The first and last frames lack overlapping neighbours: keep the original samples there.
    for (std::size_t i = window_size; i + window_size < samples.size(); ++i) samples[i] = output[i];
}

void enhance(AudioBuffer& mono, const ui::ListeningOptions& options) {
    auto& samples = mono.interleaved;
    if (samples.empty()) return;
    if (options.reduce_noise) reduce_noise(samples, options.noise_reduction);
    float gain = std::pow(10.0F, std::clamp(options.gain_db, -60.0F, 60.0F) / 20);
    if (options.normalize) {
        float peak = 0;
        for (const auto sample : samples) peak = std::max(peak, std::abs(sample));
        if (peak > 1e-6F) gain *= std::min(std::pow(10.0F, -1.0F / 20) / peak, 1000.0F); // At most +60 dB.
    }
    if (gain == 1.0F) return;
    for (auto& sample : samples) sample = std::clamp(sample * gain, -1.0F, 1.0F);
}

} // namespace cy::audio::desktop
