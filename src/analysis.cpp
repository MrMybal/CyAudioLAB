#include "dtmf_options.hpp"
#include "enf_options.hpp"
#include "operation_control.hpp"
#include "signal_stats.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>

namespace cy::audio {
namespace {

constexpr double pi = std::numbers::pi_v<double>;

void require(bool condition, const char* message) {
    if (!condition) throw Error(ErrorCode::invalid_argument, message);
}

struct Samples {
    AudioView view;
    FrameRange frames;
    ChannelSelection choice;

    Samples(AudioView audio, const Selection& selection)
        : view(audio), frames(selection.frames.value_or(FrameRange{0, audio.frame_count()})), choice(selection.channel) {
        require(audio.sample_rate > 0 && audio.channels > 0
            && audio.interleaved.size() % static_cast<std::size_t>(audio.channels) == 0, "Invalid audio view");
        require(frames.begin <= frames.end && frames.end <= audio.frame_count(), "Selection outside audio");
        const auto valid = [audio](int channel) { return channel >= 0 && channel < audio.channels; };
        switch (choice.mode) {
        case ChannelMode::single: require(valid(choice.channel), "Invalid audio channel"); break;
        case ChannelMode::average: break;
        case ChannelMode::difference:
            require(valid(choice.channel) && valid(choice.other_channel), "Invalid audio channel pair");
            break;
        default: throw Error(ErrorCode::invalid_argument, "Invalid channel mode");
        }
    }

    [[nodiscard]] std::size_t size() const { return static_cast<std::size_t>(frames.end - frames.begin); }

    [[nodiscard]] double operator[](std::size_t offset) const {
        const auto stride = static_cast<std::size_t>(view.channels);
        const auto frame = view.interleaved.subspan((static_cast<std::size_t>(frames.begin) + offset) * stride, stride);
        if (choice.mode == ChannelMode::single) return finite(frame[static_cast<std::size_t>(choice.channel)]);
        if (choice.mode == ChannelMode::difference) {
            return finite(frame[static_cast<std::size_t>(choice.channel)])
                - finite(frame[static_cast<std::size_t>(choice.other_channel)]);
        }
        double sum = 0;
        for (const float value : frame) sum += finite(value);
        return sum / static_cast<double>(stride);
    }

    [[nodiscard]] static double finite(double sample) {
        if (!std::isfinite(sample)) throw Error(ErrorCode::format, "Non-finite audio sample");
        return sample;
    }
};

double window_coefficient(Window window, std::size_t index, std::size_t length) {
    const double phase = 2 * pi * static_cast<double>(index) / static_cast<double>(length);
    switch (window) {
    case Window::rectangular: return 1;
    case Window::hann: return length == 1 ? 1 : 0.5 - 0.5 * std::cos(phase);
    case Window::hamming: return 0.54 - 0.46 * std::cos(phase);
    case Window::blackman: return length == 1 ? 1 : 0.42 - 0.5 * std::cos(phase) + 0.08 * std::cos(2 * phase);
    }
    throw Error(ErrorCode::invalid_argument, "Unknown Fourier window");
}

struct Fourier {
    FourierOptions options;
    std::vector<std::complex<double>> values;
    std::vector<std::complex<double>> roots;
    std::vector<double> window;
    double sum{};
    double sum_squares{};

    Fourier(FourierOptions settings, std::size_t available) : options(settings) {
        require(std::has_single_bit(settings.window_size) && settings.window_size >= 8
            && settings.window_size <= (1U << 20) && settings.hop_size > 0
            && settings.hop_size <= settings.window_size, "Invalid FFT window or hop size");
        require(settings.scale == SpectralScale::amplitude || settings.scale == SpectralScale::power_density,
            "Invalid spectral scale");
        values.resize(settings.window_size);
        roots.resize(settings.window_size / 2);
        window.resize(std::min(settings.window_size, available));
        for (std::size_t i = 0; i < roots.size(); ++i) {
            roots[i] = std::polar(1.0, -pi * static_cast<double>(i) / static_cast<double>(roots.size()));
        }
        for (std::size_t i = 0; i < window.size(); ++i) {
            window[i] = window_coefficient(settings.window, i, window.size());
            sum += window[i];
            sum_squares += window[i] * window[i];
        }
    }

    void transform(const Samples& input, std::size_t start) {
        std::fill(values.begin(), values.end(), std::complex<double>{});
        for (std::size_t i = 0; i < window.size(); ++i) values[i] = input[start + i] * window[i];
        const auto size = values.size();
        for (std::size_t i = 1, j = 0; i < size; ++i) {
            std::size_t bit = size >> 1;
            while (j & bit) {
                j ^= bit;
                bit >>= 1;
            }
            j ^= bit;
            if (i < j) std::swap(values[i], values[j]);
        }
        for (std::size_t width = 2; width <= size; width *= 2) {
            detail::check_operation_cancelled();
            const auto half = width / 2;
            const auto step = size / width;
            for (std::size_t start_bin = 0; start_bin < size; start_bin += width) {
                for (std::size_t i = 0; i < half; ++i) {
                    const auto a = values[start_bin + i];
                    const auto b = roots[i * step] * values[start_bin + i + half];
                    values[start_bin + i] = a + b;
                    values[start_bin + i + half] = a - b;
                }
            }
        }
    }

    [[nodiscard]] double bin(std::size_t index, int rate) const {
        const double factor = index > 0 && index < roots.size() ? 2 : 1;
        if (options.scale == SpectralScale::amplitude) return factor * std::abs(values[index]) / sum;
        return factor * std::norm(values[index]) / (rate * sum_squares);
    }

    [[nodiscard]] std::size_t windows(std::size_t length) const {
        if (!length) return 0;
        return 1 + (length > values.size() ? (length - values.size()) / options.hop_size : 0);
    }
};

void validate_band(FrequencyBand band) {
    require(std::isfinite(band.low_hz) && std::isfinite(band.high_hz) && band.low_hz >= 0
        && band.low_hz < band.high_hz, "Invalid frequency band");
}

double db(double value, double multiplier, double floor) {
    return value > 0 ? std::max(floor, multiplier * std::log10(value)) : floor;
}

std::size_t frame_duration(double seconds, int rate) {
    require(std::isfinite(seconds) && seconds > 0 && seconds <= 3600, "Invalid duration setting");
    return std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(seconds * rate)));
}

void filter(std::span<float> samples, double frequency, int rate, bool low_pass) {
    const double phase = 2 * pi * frequency / rate;
    const double cosine = std::cos(phase);
    const double alpha = std::sin(phase) / std::numbers::sqrt2_v<double>;
    const double normalizer = 1 / (1 + alpha);
    const double b0 = (low_pass ? (1 - cosine) : (1 + cosine)) * 0.5 * normalizer;
    const double b1 = (low_pass ? 2 : -2) * b0;
    const double a1 = -2 * cosine * normalizer;
    const double a2 = (1 - alpha) * normalizer;
    double state1 = 0;
    double state2 = 0;
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::frames, samples.size(), 16384);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        if (i % 16384 == 0) progress.update(i);
        auto& value = samples[i];
        const double x = value;
        const double y = b0 * x + state1;
        state1 = b1 * x - a1 * y + state2;
        state2 = b0 * x - a2 * y;
        value = static_cast<float>(y);
    }
    progress.finish(samples.size());
}

double tone_power(std::span<const double> windowed, double hz, int rate) {
    const double coefficient = 2 * std::cos(2 * pi * hz / rate);
    double previous = 0;
    double previous2 = 0;
    for (std::size_t i = 0; i < windowed.size(); ++i) {
        if (i % 16384 == 0) detail::check_operation_cancelled();
        const auto sample = windowed[i];
        const double current = sample + coefficient * previous - previous2;
        previous2 = previous;
        previous = current;
    }
    return std::max(0.0, previous * previous + previous2 * previous2 - coefficient * previous * previous2);
}

} // namespace

AudioBuffer select_audio(AudioView audio, const Selection& selection) {
    const Samples samples(audio, selection);
    AudioBuffer result{{}, audio.sample_rate, 1};
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::frames, samples.size(), 16384);
    result.interleaved.resize(samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i) {
        if (i % 16384 == 0) progress.update(i);
        result.interleaved[i] = static_cast<float>(samples[i]);
    }
    progress.finish(samples.size());
    return result;
}

AudioBuffer listen_band(AudioView audio, FrequencyBand band, const Selection& selection) {
    validate_band(band);
    require(band.high_hz <= audio.sample_rate / 2.0, "Frequency exceeds Nyquist");
    auto selected = select_audio(audio, selection);
    if (band.low_hz > 0) filter(selected.interleaved, band.low_hz, audio.sample_rate, false);
    if (band.high_hz < audio.sample_rate / 2.0) filter(selected.interleaved, band.high_hz, audio.sample_rate, true);
    return selected;
}

std::vector<WaveformPoint> waveform(AudioView audio, std::size_t max_points, const Selection& selection) {
    require(max_points > 0, "Waveform resolution must be positive");
    const Samples samples(audio, selection);
    std::vector<WaveformPoint> points;
    if (!samples.size()) return points;
    const auto width = 1 + (samples.size() - 1) / max_points;
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::frames, samples.size(), 16384);
    points.reserve(1 + (samples.size() - 1) / width);
    for (std::size_t start = 0; start < samples.size();) {
        const auto end = start + std::min(width, samples.size() - start);
        double low = samples[start];
        double high = low;
        double energy = 0;
        for (std::size_t i = start; i < end; ++i) {
            if (i % 16384 == 0) progress.update(i);
            const double sample = samples[i];
            low = std::min(low, sample);
            high = std::max(high, sample);
            energy += sample * sample;
        }
        points.push_back({{samples.frames.begin + start, samples.frames.begin + end},
            static_cast<float>(low), static_cast<float>(high), std::sqrt(energy / static_cast<double>(end - start))});
        start = end;
    }
    progress.finish(samples.size());
    return points;
}

SignalStats measure(AudioView audio, const Selection& selection, double full_scale_threshold) {
    require(detail::valid_full_scale_threshold(full_scale_threshold), "Invalid full-scale threshold");
    const Samples samples(audio, selection);
    detail::SignalStatsAccumulator stats;
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::frames, samples.size(), 16384);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        if (i % 16384 == 0) progress.update(i);
        stats.add(samples[i], full_scale_threshold);
    }
    progress.finish(samples.size());
    return stats.finish();
}

Spectrogram spectrogram(AudioView audio, const FourierOptions& options, const Selection& selection) {
    const Samples samples(audio, selection);
    Fourier fft(options, samples.size());
    const auto bin_count = fft.roots.size() + 1;
    Spectrogram result{static_cast<double>(audio.sample_rate) / static_cast<double>(options.window_size),
        options.scale, options, bin_count, {}, {}};
    const auto frames = fft.windows(samples.size());
    require(frames <= result.bins.max_size() / bin_count, "Spectrogram too large");
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::windows, frames, 32);
    result.bins.resize(frames * bin_count);
    result.window_start_frames.reserve(frames);
    for (std::size_t i = 0; i < frames; ++i) {
        progress.update(i);
        const auto start = i * options.hop_size;
        fft.transform(samples, start);
        result.window_start_frames.push_back(samples.frames.begin + start);
        for (std::size_t bin = 0; bin < bin_count; ++bin) {
            const auto value = static_cast<float>(fft.bin(bin, audio.sample_rate));
            if (!std::isfinite(value)) throw Error(ErrorCode::format, "The audio contains values too large for a spectrogram");
            result.bins[i * bin_count + bin] = value;
        }
    }
    progress.finish(frames);
    return result;
}

Spectrum spectrum(AudioView audio, const FourierOptions& options, const Selection& selection) {
    const Samples samples(audio, selection);
    Fourier fft(options, samples.size());
    Spectrum result{static_cast<double>(audio.sample_rate) / static_cast<double>(options.window_size), options.scale, {}};
    const auto frames = fft.windows(samples.size());
    if (!frames) return result;
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::windows, frames, 32);
    result.bins.resize(fft.roots.size() + 1);
    for (std::size_t i = 0; i < frames; ++i) {
        progress.update(i);
        fft.transform(samples, i * options.hop_size);
        for (std::size_t bin = 0; bin < result.bins.size(); ++bin) result.bins[bin] += fft.bin(bin, audio.sample_rate);
    }
    for (auto& bin : result.bins) bin /= static_cast<double>(frames);
    progress.finish(frames);
    return result;
}

std::vector<SpectralPeak> spectral_peaks(const Spectrum& spectrum, std::size_t max_peaks,
    std::optional<FrequencyBand> band) {
    require(std::isfinite(spectrum.bin_width_hz) && spectrum.bin_width_hz > 0, "Invalid spectrum bin width");
    if (band) validate_band(*band);
    std::vector<SpectralPeak> peaks;
    for (std::size_t i = 1; i + 1 < spectrum.bins.size(); ++i) {
        if (i % 16384 == 0) detail::check_operation_cancelled();
        const double value = spectrum.bins[i];
        if (!(value > spectrum.bins[i - 1] && value >= spectrum.bins[i + 1])) continue;
        const double x = static_cast<double>(i);
        const double left = db(spectrum.bins[i - 1], 1, -300);
        const double middle = db(value, 1, -300);
        const double right = db(spectrum.bins[i + 1], 1, -300);
        const double curvature = left - 2 * middle + right;
        const double delta = curvature < 0 ? std::clamp(0.5 * (left - right) / curvature, -0.5, 0.5) : 0;
        const double frequency = (x + delta) * spectrum.bin_width_hz;
        if (!band || (frequency >= band->low_hz && frequency <= band->high_hz)) peaks.push_back({frequency, value});
    }
    const auto count = std::min(max_peaks, peaks.size());
    std::partial_sort(peaks.begin(), peaks.begin() + static_cast<std::ptrdiff_t>(count), peaks.end(),
        [](const auto& a, const auto& b) { return a.value > b.value; });
    peaks.resize(count);
    return peaks;
}

double spectral_db(double value, SpectralScale scale, double floor_db) {
    require(std::isfinite(value) && value >= 0 && std::isfinite(floor_db), "Invalid decibel conversion value");
    require(scale == SpectralScale::amplitude || scale == SpectralScale::power_density, "Invalid spectral scale");
    return db(value, scale == SpectralScale::amplitude ? 20 : 10, floor_db);
}

std::vector<Finding> scan(AudioView audio, const ScanOptions& options, const Selection& selection) {
    const Samples samples(audio, selection);
    require(std::isfinite(options.silence_dbfs) && options.silence_dbfs <= 0
        && std::isfinite(options.full_scale_threshold) && options.full_scale_threshold > 0
        && options.minimum_full_scale_frames > 0
        && std::isfinite(options.level_jump_db) && options.level_jump_db > 0
        && std::isfinite(options.spectral_change_db) && options.spectral_change_db > 0
        && std::isfinite(options.tone_prominence_db) && options.tone_prominence_db > 0
        && std::isfinite(options.minimum_tone_hz) && options.minimum_tone_hz >= 0, "Invalid scan options");
    const auto silence_frames = frame_duration(options.minimum_silence_seconds, audio.sample_rate);
    const auto tone_frames = frame_duration(options.minimum_tone_seconds, audio.sample_rate);
    const auto block = frame_duration(options.scan_window_seconds, audio.sample_rate);
    require(block <= (1U << 20), "Scan window too large");
    std::vector<Finding> results;
    const auto range = [&samples](std::size_t begin, std::size_t end) {
        return FrameRange{samples.frames.begin + begin, samples.frames.begin + end};
    };
    std::size_t full_scale_start = 0;
    std::size_t full_scale_length = 0;
    double full_scale_peak = 0;
    const auto total = static_cast<std::uint64_t>(samples.size()) * 2;
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::frames, total, 16384);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        if (i % 16384 == 0) progress.update(i);
        const double magnitude = std::abs(samples[i]);
        if (magnitude >= options.full_scale_threshold) {
            if (full_scale_length++ == 0) full_scale_start = i;
            full_scale_peak = std::max(full_scale_peak, magnitude);
        } else if (full_scale_length) {
            if (full_scale_length >= options.minimum_full_scale_frames) {
                results.push_back({FindingKind::full_scale, range(full_scale_start, i), {}, full_scale_peak});
            }
            full_scale_length = 0;
            full_scale_peak = 0;
        }
    }
    if (full_scale_length >= options.minimum_full_scale_frames) {
        results.push_back({FindingKind::full_scale, range(full_scale_start, samples.size()), {}, full_scale_peak});
    }

    const auto fft_size = std::max<std::size_t>(8, std::bit_ceil(block));
    Fourier fft({fft_size, fft_size, Window::hann, SpectralScale::power_density}, std::min(block, samples.size()));
    const double bin_hz = static_cast<double>(audio.sample_rate) / static_cast<double>(fft_size);
    const double nyquist = audio.sample_rate / 2.0;
    const std::array<double, 5> edges{0, nyquist / 16, nyquist / 4, nyquist / 2, nyquist};
    std::array<double, 4> previous_bands{};
    double previous_level = -160;
    bool previous_spectrum = false;
    std::size_t silence_start = 0;
    std::size_t silence_length = 0;
    double silence_level = -160;
    std::size_t tone_start = 0;
    std::size_t tone_length = 0;
    std::size_t tone_bin = 0;
    double tone_strength = 0;
    const auto finish_silence = [&](std::size_t end) {
        if (silence_length >= silence_frames) {
            results.push_back({FindingKind::silence, range(silence_start, end), {}, silence_level});
        }
        silence_length = 0;
        silence_level = -160;
    };
    const auto finish_tone = [&](std::size_t end) {
        if (tone_length >= tone_frames) {
            const auto frequency = static_cast<double>(tone_bin) * bin_hz;
            results.push_back({FindingKind::persistent_tone, range(tone_start, end),
                FrequencyBand{frequency - bin_hz, std::min(nyquist, frequency + bin_hz)}, tone_strength});
        }
        tone_length = 0;
    };
    for (std::size_t start = 0; start < samples.size();) {
        progress.update(static_cast<std::uint64_t>(samples.size()) + start);
        const auto count = std::min(block, samples.size() - start);
        double energy = 0;
        for (std::size_t i = 0; i < count; ++i) {
            if (i % 16384 == 0) detail::check_operation_cancelled();
            const auto sample = samples[start + i];
            energy += sample * sample;
        }
        const double level = db(energy / static_cast<double>(count), 10, -160);
        if (level <= options.silence_dbfs) {
            if (!silence_length) silence_start = start;
            silence_length += count;
            silence_level = std::max(silence_level, level);
        } else {
            finish_silence(start);
        }
        if (start && std::abs(level - previous_level) >= options.level_jump_db
            && std::max(level, previous_level) > options.silence_dbfs) {
            results.push_back({FindingKind::level_jump, range(start, start + count), {}, level - previous_level});
        }

        if (count == fft.window.size() && level > options.silence_dbfs) {
            fft.transform(samples, start);
            std::array<double, 4> bands{};
            std::size_t band = 0;
            std::size_t best = 0;
            double best_power = 0;
            for (std::size_t i = 1; i <= fft.roots.size(); ++i) {
                const double frequency = static_cast<double>(i) * bin_hz;
                const double power = fft.bin(i, audio.sample_rate) * bin_hz;
                while (band + 1 < bands.size() && frequency >= edges[band + 1]) ++band;
                bands[band] += power;
                if (i < fft.roots.size() && frequency >= options.minimum_tone_hz && power > best_power) {
                    best = i;
                    best_power = power;
                }
            }
            if (previous_spectrum) {
                for (std::size_t i = 0; i < bands.size(); ++i) {
                    const double current = db(bands[i], 10, -100);
                    const double previous = db(previous_bands[i], 10, -100);
                    const double change = (current - level) - (previous - previous_level);
                    if (std::abs(change) >= options.spectral_change_db && std::max(current, previous) > options.silence_dbfs) {
                        results.push_back({FindingKind::spectral_change, range(start, start + count),
                            FrequencyBand{edges[i], edges[i + 1]}, change});
                    }
                }
            }
            previous_spectrum = true;
            previous_bands = bands;
            double floor = 0;
            std::size_t reference_bins = 0;
            if (best) {
                const auto left = best > 8 ? best - 8 : 1;
                const auto right = std::min(best + 8, fft.roots.size());
                for (std::size_t i = left; i <= right; ++i) {
                    if (i + 2 >= best && i <= best + 2) continue;
                    floor += fft.bin(i, audio.sample_rate) * bin_hz;
                    ++reference_bins;
                }
            }
            const double strength = best && reference_bins
                ? db(best_power / std::max(1e-20, floor / static_cast<double>(reference_bins)), 10, 0) : 0;
            if (strength >= options.tone_prominence_db) {
                if (tone_length && (best + 1 < tone_bin || best > tone_bin + 1)) finish_tone(start);
                if (!tone_length) {
                    tone_bin = best;
                    tone_start = start;
                    tone_strength = strength;
                }
                tone_strength = std::min(tone_strength, strength);
                tone_length += count;
            } else {
                finish_tone(start);
            }
        } else {
            previous_spectrum = false;
            finish_tone(start);
        }
        previous_level = level;
        start += count;
    }
    finish_silence(samples.size());
    finish_tone(samples.size());
    std::stable_sort(results.begin(), results.end(), [](const auto& a, const auto& b) {
        return a.frames.begin < b.frames.begin;
    });
    progress.finish(total);
    return results;
}

std::optional<std::size_t> detail::dtmf_window_frames(const DtmfOptions& options, int sample_rate) {
    if (sample_rate < 4000 || !(options.window_seconds > 0 && options.window_seconds <= 3600) ||
        !options.minimum_consecutive_windows || !(std::isfinite(options.minimum_mean_power) && options.minimum_mean_power > 0) ||
        !(options.minimum_pair_energy_fraction > 0 && options.minimum_pair_energy_fraction <= 1) ||
        !(options.minimum_group_power_ratio > 0 && options.minimum_group_power_ratio <= 1) ||
        !(std::isfinite(options.minimum_peak_dominance_ratio) && options.minimum_peak_dominance_ratio >= 1)) return {};
    const double frames = std::ceil(options.window_seconds * sample_rate);
    if (frames < 3 || frames >= static_cast<double>(std::numeric_limits<std::size_t>::max())) return {};
    return static_cast<std::size_t>(frames);
}

std::vector<DtmfEvent> detect_dtmf(AudioView audio, const Selection& selection) {
    return detail::detect_dtmf_with_options(audio, selection, DtmfOptions{});
}

std::vector<DtmfEvent> detail::detect_dtmf_with_options(AudioView audio, const Selection& selection, const DtmfOptions& options) {
    const Samples samples(audio, selection);
    constexpr std::array<double, 8> frequencies{697, 770, 852, 941, 1209, 1336, 1477, 1633};
    const auto window_length = detail::dtmf_window_frames(options, audio.sample_rate);
    require(window_length.has_value(), "Invalid DTMF settings or sample rate");
    const auto length = *window_length;
    if (samples.size() / length < options.minimum_consecutive_windows) return {};
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::windows, samples.size() / length, 32);
    std::vector<double> tapered(length);
    std::vector<double> window(length);
    double gain = 0;
    for (std::size_t i = 0; i < length; ++i) {
        window[i] = window_coefficient(Window::hann, i, length);
        gain += window[i];
    }
    std::vector<DtmfEvent> events;
    DtmfEvent current;
    const auto flush = [&] {
        if (current.symbol && (current.frames.end - current.frames.begin) / length >= options.minimum_consecutive_windows) {
            events.push_back(current);
        }
        current = {};
    };
    for (std::size_t start = 0; samples.size() - start >= length; start += length) {
        progress.update(start / length);
        double sum_squares = 0;
        for (std::size_t i = 0; i < length; ++i) {
            const double value = samples[start + i];
            tapered[i] = value * window[i];
            sum_squares += value * value;
        }
        const double mean_power = sum_squares / static_cast<double>(length);
        if (mean_power < options.minimum_mean_power) {
            flush();
            continue;
        }
        std::array<double, 8> energy{};
        for (std::size_t i = 0; i < energy.size(); ++i) {
            energy[i] = 2 * tone_power(tapered, frequencies[i], audio.sample_rate) / (gain * gain);
        }
        const auto row = static_cast<std::size_t>(std::max_element(energy.begin(), energy.begin() + 4) - energy.begin());
        const auto col = static_cast<std::size_t>(std::max_element(energy.begin() + 4, energy.end()) - energy.begin());
        const auto low = energy[row];
        const auto high = energy[col];
        energy[row] = 0;
        energy[col] = 0;
        const double fraction = (low + high) / mean_power;
        if (fraction < options.minimum_pair_energy_fraction || low < high * options.minimum_group_power_ratio ||
            high < low * options.minimum_group_power_ratio ||
            low < options.minimum_peak_dominance_ratio * *std::max_element(energy.begin(), energy.begin() + 4) ||
            high < options.minimum_peak_dominance_ratio * *std::max_element(energy.begin() + 4, energy.end())) {
            flush();
            continue;
        }
        const auto symbol = detail::dtmf_symbols[row * 4 + col - 4];
        if (symbol != current.symbol) {
            flush();
            current = {symbol, {samples.frames.begin + start, 0}, 1};
        }
        current.frames.end = samples.frames.begin + start + length;
        current.pair_energy_fraction = std::min(current.pair_energy_fraction, std::min(1.0, fraction));
    }
    flush();
    progress.finish(samples.size() / length);
    return events;
}

std::optional<detail::EnfGrid> detail::enf_grid(const EnfOptions& options, int sample_rate) {
    const auto frame_limit = static_cast<double>(std::numeric_limits<std::size_t>::max());
    if (sample_rate <= 0 || !std::isfinite(options.nominal_hz) || !(options.search_radius_hz > 0 && options.search_radius_hz <= 5) ||
        options.nominal_hz - options.search_radius_hz <= 0 || options.nominal_hz + options.search_radius_hz >= sample_rate / 2.0 ||
        !(options.window_seconds >= 1 && options.window_seconds <= 60) || !(options.hop_seconds > 0 && options.hop_seconds <= 3600) ||
        !std::isfinite(options.minimum_prominence_db) || options.minimum_prominence_db <= 0 ||
        std::ceil(options.window_seconds * sample_rate) >= frame_limit || std::ceil(options.hop_seconds * sample_rate) >= frame_limit) {
        return {};
    }
    return EnfGrid{frame_duration(options.window_seconds, sample_rate), frame_duration(options.hop_seconds, sample_rate)};
}

std::vector<EnfPoint> trace_enf(AudioView audio, const EnfOptions& options, const Selection& selection) {
    const Samples samples(audio, selection);
    const auto grid = detail::enf_grid(options, audio.sample_rate);
    require(grid.has_value(), "Invalid ENF settings");
    const auto [length, hop] = *grid;
    std::vector<EnfPoint> points;
    if (samples.size() < length) return points;
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::windows, 1 + (samples.size() - length) / hop);
    const double step = 1 / (4 * options.window_seconds);
    const auto sides = static_cast<int>(std::floor(options.search_radius_hz / step));
    require(sides >= 2, "ENF search band too narrow for window length");
    std::vector<double> signal(length);
    std::vector<double> window(length);
    std::vector<double> powers(static_cast<std::size_t>(2 * sides + 1));
    std::vector<double> floor;
    floor.reserve(powers.size());
    for (std::size_t i = 0; i < length; ++i) {
        if (i % 16384 == 0) detail::check_operation_cancelled();
        window[i] = window_coefficient(Window::hann, i, length);
    }
    for (std::size_t start = 0; samples.size() - start >= length;) {
        for (std::size_t i = 0; i < length; ++i) {
            if (i % 16384 == 0) detail::check_operation_cancelled();
            signal[i] = samples[start + i] * window[i];
        }
        for (std::size_t i = 0; i < powers.size(); ++i) {
            const double hz = options.nominal_hz + (static_cast<double>(i) - sides) * step;
            powers[i] = tone_power(signal, hz, audio.sample_rate);
        }
        const auto best = static_cast<std::size_t>(std::max_element(powers.begin(), powers.end()) - powers.begin());
        floor.clear();
        for (std::size_t i = 0; i < powers.size(); ++i) {
            if (i + 4 < best || i > best + 4) floor.push_back(powers[i]);
        }
        double prominence = 0;
        if (!floor.empty()) {
            const auto middle = floor.begin() + static_cast<std::ptrdiff_t>(floor.size() / 2);
            std::nth_element(floor.begin(), middle, floor.end());
            prominence = db(powers[best] / std::max(1e-25, *middle), 10, 0);
        }
        EnfPoint point{samples.frames.begin + start + length / 2, {}, prominence};
        if (best > 0 && best + 1 < powers.size() && prominence >= options.minimum_prominence_db) {
            const auto l = db(powers[best - 1], 1, -300);
            const auto m = db(powers[best], 1, -300);
            const auto r = db(powers[best + 1], 1, -300);
            const auto curvature = l - 2 * m + r;
            const double delta = curvature < 0 ? std::clamp(0.5 * (l - r) / curvature, -0.5, 0.5) : 0;
            point.frequency_hz = options.nominal_hz + (static_cast<double>(best) - sides + delta) * step;
        }
        points.push_back(point);
        progress.update(points.size());
        if (hop > samples.size() - start) break;
        start += hop;
    }
    progress.finish(points.size());
    return points;
}

std::optional<EnfMatch> match_enf(std::span<const EnfPoint> trace,
    std::span<const std::optional<double>> reference_hz, std::size_t minimum_points) {
    require(minimum_points >= 3, "ENF matching needs at least three paired points");
    if (trace.size() < minimum_points || reference_hz.size() < trace.size()) return {};
    for (const auto& point : trace) require(detail::usable_enf_frequency(point.frequency_hz), "Invalid ENF trace frequency");
    for (const auto value : reference_hz) require(detail::usable_enf_frequency(value), "Invalid ENF reference frequency");
    std::optional<EnfMatch> best;
    const auto alignments = reference_hz.size() - trace.size() + 1;
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::items, alignments, 32);
    for (std::size_t offset = 0; offset <= reference_hz.size() - trace.size(); ++offset) {
        progress.update(offset);
        std::size_t count = 0;
        double mean_x = 0;
        double mean_y = 0;
        double covariance = 0;
        double variance_x = 0;
        double variance_y = 0;
        for (std::size_t i = 0; i < trace.size(); ++i) {
            if (i % 16384 == 0) detail::check_operation_cancelled();
            if (!trace[i].frequency_hz || !reference_hz[offset + i]) continue;
            const double x = *trace[i].frequency_hz;
            const double y = *reference_hz[offset + i];
            const double dx = x - mean_x;
            const double dy = y - mean_y;
            const double n = static_cast<double>(++count);
            mean_x += dx / n;
            mean_y += dy / n;
            variance_x += dx * (x - mean_x);
            variance_y += dy * (y - mean_y);
            covariance += dx * (y - mean_y);
        }
        if (count < minimum_points || variance_x <= 0 || variance_y <= 0) continue;
        const double correlation = std::clamp(covariance / (std::sqrt(variance_x) * std::sqrt(variance_y)), -1.0, 1.0);
        if (!best || correlation > best->correlation || (correlation == best->correlation && count > best->matched_points)) {
            best = EnfMatch{offset, count, correlation};
        }
    }
    progress.finish(alignments);
    return best;
}

} // namespace cy::audio
