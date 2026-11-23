#include "support.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <numbers>

namespace cy::audio::tools::test {
namespace {

std::size_t at(double seconds, int rate) {
    return static_cast<std::size_t>(seconds * rate);
}

// Level of one tone, in dB relative to a unit-amplitude sine, measured with a Hann-windowed Goertzel.
double tone_db(std::span<const float> samples, int rate, double hz, double begin_s, double end_s) {
    const auto begin = std::min(at(begin_s, rate), samples.size());
    const auto end = std::min(at(end_s, rate), samples.size());
    const auto count = end - begin;
    const auto coefficient = 2 * std::cos(2 * std::numbers::pi * hz / rate);
    double s1 = 0;
    double s2 = 0;
    double window_sum = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const auto window = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(count - 1));
        window_sum += window;
        const auto s = samples[begin + i] * window + coefficient * s1 - s2;
        s2 = s1;
        s1 = s;
    }
    const auto power = std::max(0.0, s1 * s1 + s2 * s2 - coefficient * s1 * s2);
    const auto amplitude = 2 * std::sqrt(power) / std::max(window_sum, 1e-12);
    return 20 * std::log10(std::max(amplitude, 1e-12));
}

double rms_db(std::span<const float> samples, int rate, double begin_s, double end_s) {
    const auto begin = std::min(at(begin_s, rate), samples.size());
    const auto end = std::min(at(end_s, rate), samples.size());
    return 20 * std::log10(std::max(rms(samples.subspan(begin, end - begin)), 1e-12));
}

double peak(std::span<const float> samples) {
    double result = 0;
    for (const auto sample : samples) result = std::max(result, std::abs(static_cast<double>(sample)));
    return result;
}

std::vector<float> difference(std::span<const float> a, std::span<const float> b) {
    std::vector<float> result(std::min(a.size(), b.size()));
    for (std::size_t i = 0; i < result.size(); ++i) result[i] = a[i] - b[i];
    return result;
}

std::string number_text(double value) {
    return std::to_string(std::round(value * 100) / 100);
}

// Runs a processor and checks the output contract: mono, same length and rate, finite samples.
std::vector<float> run(const PluginRequest& request, std::string_view id) {
    Context context;
    const auto output = plugin(id).process(request, context);
    const auto frames = request.input.audio.frame_count();
    require(output.channels == 1, std::string(id) + ": output is not mono");
    require(output.sample_rate == request.input.audio.sample_rate, std::string(id) + ": sample rate changed");
    require(output.interleaved.size() == frames, std::string(id) + ": frame count changed");
    for (const auto sample : output.interleaved) require(std::isfinite(sample), std::string(id) + ": non-finite output");
    return output.interleaved;
}

std::vector<float> run(std::string_view id, const std::vector<float>& samples, int rate, const PluginParameters& given = {},
    std::uint64_t first_frame = 0) {
    return run(request(plugin(id), samples, rate, given, first_frame), id);
}

void report(const std::string& line) {
    std::cout << "  restoration: " << line << '\n';
}

void test_dehum() {
    constexpr int rate = 48000;
    const auto hum = [&](double fundamental) {
        std::vector<float> signal(at(4, rate), 0.0F);
        for (int harmonic = 1; harmonic <= 5; ++harmonic) {
            add(signal, sine(rate, 4, fundamental * harmonic, 0.1 / harmonic, 0.3 * harmonic));
        }
        return signal;
    };
    auto input = hum(50);
    add(input, sine(rate, 4, 1000, 0.3));
    const auto output = run("cy.dehum", input, rate);
    double worst = 1e9;
    for (int harmonic = 1; harmonic <= 5; ++harmonic) {
        const auto drop = tone_db(input, rate, 50.0 * harmonic, 1, 4) - tone_db(output, rate, 50.0 * harmonic, 1, 4);
        worst = std::min(worst, drop);
    }
    const auto tone_change = tone_db(output, rate, 1000, 1, 4) - tone_db(input, rate, 1000, 1, 4);
    require(worst > 30, "dehum: 50 Hz hum reduced by only " + number_text(worst) + " dB");
    require(std::abs(tone_change) < 1, "dehum: 1 kHz tone changed by " + number_text(tone_change) + " dB");

    const auto sixty = hum(60);
    const auto sixty_out = run("cy.dehum", sixty, rate);
    const auto sixty_drop = tone_db(sixty, rate, 60, 1, 4) - tone_db(sixty_out, rate, 60, 1, 4);
    require(sixty_drop > 30, "dehum: automatic mode left 60 Hz hum (" + number_text(sixty_drop) + " dB)");

    const auto off = hum(50.3);
    const auto off_out = run("cy.dehum", off, rate);
    const auto off_drop = tone_db(off, rate, 50.3, 1, 4) - tone_db(off_out, rate, 50.3, 1, 4);
    require(off_drop > 30, "dehum: 50.3 Hz hum not refined (" + number_text(off_drop) + " dB)");

    const auto fixed = run("cy.dehum", input, rate, values({{"fundamental", std::string("hz60")}}));
    const auto fixed_drop = tone_db(input, rate, 50, 1, 4) - tone_db(fixed, rate, 50, 1, 4);
    require(fixed_drop < 3, "dehum: fixed 60 Hz mode removed 50 Hz hum");
    report("dehum 50 Hz -" + number_text(worst) + " dB, 1 kHz " + number_text(tone_change) + " dB, auto 60 Hz -"
        + number_text(sixty_drop) + " dB, 50.3 Hz -" + number_text(off_drop) + " dB");
}

void test_denoise() {
    constexpr int rate = 48000;
    auto input = noise(rate, 6, 0.02, 7);
    const auto tone = sine(rate, 4, 1000, 0.3);
    add(input, tone, at(2, rate));
    const auto noise_before = rms_db(input, rate, 0.5, 1.5);
    const auto tone_before = tone_db(input, rate, 1000, 3, 5.5);

    const auto blind = run("cy.denoise", input, rate);
    const auto blind_drop = noise_before - rms_db(blind, rate, 0.5, 1.5);
    const auto blind_tone = tone_db(blind, rate, 1000, 3, 5.5) - tone_before;
    require(blind_drop > 10, "denoise: noise lowered by only " + number_text(blind_drop) + " dB without a sample");
    require(std::abs(blind_tone) < 1, "denoise: tone changed by " + number_text(blind_tone) + " dB");

    const auto sample = noise(rate, 2, 0.02, 99);
    auto with_sample = request(plugin("cy.denoise"), input, rate);
    with_sample.reference = PluginAudio{AudioView{sample, rate, 1}, 0, 1};
    const auto guided = run(with_sample, "cy.denoise");
    const auto guided_drop = noise_before - rms_db(guided, rate, 0.5, 1.5);
    const auto guided_tone = tone_db(guided, rate, 1000, 3, 5.5) - tone_before;
    require(guided_drop > 10, "denoise: noise lowered by only " + number_text(guided_drop) + " dB with a sample");
    require(std::abs(guided_tone) < 1, "denoise: tone changed by " + number_text(guided_tone) + " dB with a sample");
    report("denoise noise -" + number_text(blind_drop) + " dB (sample -" + number_text(guided_drop) + " dB), tone "
        + number_text(blind_tone) + " dB");
}

void test_equalizer() {
    constexpr int rate = 48000;
    auto input = sine(rate, 3, 80, 0.2);
    add(input, sine(rate, 3, 1000, 0.2));
    add(input, sine(rate, 3, 7000, 0.2));
    const auto output = run("cy.equalizer", input, rate, values({{"preset", std::string("telephone")}}));
    const auto low = tone_db(input, rate, 80, 1, 3) - tone_db(output, rate, 80, 1, 3);
    const auto high = tone_db(input, rate, 7000, 1, 3) - tone_db(output, rate, 7000, 1, 3);
    const auto mid = tone_db(output, rate, 1000, 1, 3) - tone_db(input, rate, 1000, 1, 3);
    require(low > 20 && high > 20, "equalizer: telephone band leaves 80 Hz or 7 kHz");
    require(std::abs(mid) < 1, "equalizer: telephone band changes 1 kHz by " + number_text(mid) + " dB");

    const auto bell = run("cy.equalizer", input, rate,
        values({{"bell2_hz", 1000.0}, {"bell2_gain_db", 6.0}, {"bell2_q", 2.0}}));
    const auto boost = tone_db(bell, rate, 1000, 1, 3) - tone_db(input, rate, 1000, 1, 3);
    require(std::abs(boost - 6) < 0.3, "equalizer: bell boost is " + number_text(boost) + " dB");
    const auto unchanged = run("cy.equalizer", input, rate);
    require(rms(difference(unchanged, input)) < 1e-6, "equalizer: default settings are not neutral");
    report("equalizer telephone 80 Hz -" + number_text(low) + " dB, 7 kHz -" + number_text(high) + " dB, 1 kHz "
        + number_text(mid) + " dB, bell " + number_text(boost) + " dB");
}

void test_dynamics() {
    constexpr int rate = 48000;
    const auto quiet = sine(rate, 6, 300, 0.01 * std::sqrt(2.0));
    const auto levelled = run("cy.dynamics", quiet, rate);
    const auto level = rms_db(levelled, rate, 2, 6);
    require(std::abs(level + 20) < 2, "dynamics: leveller output at " + number_text(level) + " dBFS");
    const auto ceiling = std::pow(10.0, -1.0 / 20) + 1e-6;
    require(peak(levelled) <= ceiling, "dynamics: leveller output above -1 dBFS");

    // Quiet noise between loud passages must not be pumped up beyond the held gain.
    auto mixed = sine(rate, 6, 300, 0.95);
    for (auto i = at(2, rate); i < at(4, rate); ++i) mixed[i] = 0.0F;
    const auto loud = run("cy.dynamics", mixed, rate);
    require(peak(loud) <= ceiling, "dynamics: loud leveller output above -1 dBFS");
    require(peak(std::span(loud).subspan(at(2.5, rate), at(1, rate))) == 0, "dynamics: silence changed");

    const auto compressed = run("cy.dynamics", mixed, rate, values({{"mode", std::string("compressor")}}));
    require(peak(compressed) <= ceiling, "dynamics: compressor output above -1 dBFS");
    const auto reduction = rms_db(mixed, rate, 0.5, 1.5) - rms_db(compressed, rate, 0.5, 1.5);
    require(reduction > 10, "dynamics: compressor reduced a loud tone by only " + number_text(reduction) + " dB");

    auto gated_input = sine(rate, 4, 300, 0.3);
    add(gated_input, noise(rate, 4, 0.001, 3));
    for (auto i = at(2, rate); i < gated_input.size(); ++i) gated_input[i] = 0.001F * std::sin(static_cast<float>(i));
    const auto gated = run("cy.dynamics", gated_input, rate, values({{"mode", std::string("gate")}, {"threshold_db", -40.0}}));
    const auto gate_drop = rms_db(gated_input, rate, 3.2, 4) - rms_db(gated, rate, 3.2, 4);
    const auto gate_keep = rms_db(gated, rate, 0.5, 1.5) - rms_db(gated_input, rate, 0.5, 1.5);
    require(gate_drop > 20 && std::abs(gate_keep) < 0.5, "dynamics: gate did not lower the quiet part");
    report("dynamics leveller " + number_text(level) + " dBFS, peak " + number_text(20 * std::log10(peak(levelled)))
        + " dBFS, compressor -" + number_text(reduction) + " dB, gate -" + number_text(gate_drop) + " dB");
}

void test_declick() {
    constexpr int rate = 48000;
    // Longer than one processing chunk (2^20 samples), with clicks right at the chunk boundary.
    const auto clean = sine(rate, 23, 440, 0.3);
    auto clicked = clean;
    for (std::size_t i = 1000; i < clicked.size(); i += 4801) clicked[i] += (i / 4801) % 2 ? 0.8F : -0.7F;
    for (const std::size_t i : {(1U << 20) - 1, 1U << 20, (1U << 20) + 9}) clicked[i] += 0.6F;
    const auto output = run("cy.declick", clicked, rate);
    const auto before = rms(difference(clicked, clean));
    const auto after = rms(difference(output, clean));
    const auto gain = 20 * std::log10(before / std::max(after, 1e-12));
    require(gain > 20, "declick: clicks lowered by only " + number_text(gain) + " dB");
    const auto boundary = std::span(output).subspan((1U << 20) - 64, 128);
    const auto reference = std::span(clean).subspan((1U << 20) - 64, 128);
    require(peak(difference(boundary, reference)) < 0.02, "declick: clicks left at a chunk boundary");
    report("declick error -" + number_text(gain) + " dB");
}

double declip_ratio(const std::vector<float>& original, int rate) {
    auto clipped = original;
    for (auto& sample : clipped) sample = std::clamp(sample, -0.6F, 0.6F);
    const auto output = run("cy.declip", clipped, rate);
    require(peak(output) <= 1, "declip: output above full scale");
    const auto gain = std::pow(10.0, -6.0 / 20);
    std::vector<float> restored(output.size());
    for (std::size_t i = 0; i < output.size(); ++i) restored[i] = static_cast<float>(output[i] / gain);
    return rms(difference(restored, original)) / rms(difference(clipped, original));
}

void test_declip() {
    constexpr int rate = 48000;
    const auto pure = declip_ratio(sine(rate, 1, 220, 0.8), rate);
    auto rich = sine(rate, 1, 220, 0.8);
    add(rich, sine(rate, 1, 660, 0.1, 0.4));
    const auto harmonic = declip_ratio(rich, rate);
    require(pure < 0.2, "declip: sine error ratio " + number_text(pure));
    require(harmonic < 0.7, "declip: harmonic signal error ratio " + number_text(harmonic));
    report("declip error " + number_text(20 * std::log10(pure)) + " dB (sine), " + number_text(20 * std::log10(harmonic))
        + " dB (with a third harmonic) relative to the clipped signal");
}

void test_stereo() {
    constexpr int rate = 48000;
    const auto stereo_request = [&](const std::vector<float>& left, const std::vector<float>& right, std::vector<float>& storage,
                                    const PluginParameters& given) {
        storage.resize(left.size() * 2);
        for (std::size_t i = 0; i < left.size(); ++i) {
            storage[2 * i] = left[i];
            storage[2 * i + 1] = right[i];
        }
        PluginRequest result;
        result.input = {AudioView{storage, rate, 2}, 0, 2};
        result.parameters = resolve_parameters(plugin("cy.stereo").descriptor(), given);
        return result;
    };
    const auto left = sine(rate, 1, 300, 0.4);
    const auto right = sine(rate, 1, 700, 0.3);
    std::vector<float> storage;
    const auto expect = [&](const std::string& mode, const std::function<float(std::size_t)>& value) {
        const auto output = run(stereo_request(left, right, storage, values({{"mode", mode}})), "cy.stereo");
        for (std::size_t i = 0; i < output.size(); ++i) {
            require(std::abs(output[i] - value(i)) < 1e-6, "stereo: wrong " + mode + " output");
        }
    };
    expect("left", [&](std::size_t i) { return left[i]; });
    expect("right", [&](std::size_t i) { return right[i]; });
    expect("mid", [&](std::size_t i) { return 0.5F * (left[i] + right[i]); });
    expect("side", [&](std::size_t i) { return 0.5F * (left[i] - right[i]); });

    const auto source = noise(rate, 2, 0.2, 5);
    std::vector<float> delayed(source.size(), 0.0F);
    for (std::size_t i = 12; i < source.size(); ++i) delayed[i] = source[i - 12];
    const auto aligned = run(stereo_request(source, delayed, storage, values({{"mode", std::string("aligned_mid")}})), "cy.stereo");
    double error = 0;
    for (std::size_t i = 0; i + 12 < source.size(); ++i) error = std::max(error, std::abs(static_cast<double>(aligned[i] - source[i])));
    require(error < 1e-5, "stereo: aligned mid did not recover a 12-sample lag");

    const auto single = run("cy.stereo", left, rate);
    require(rms(difference(single, left)) == 0, "stereo: mono input not passed through");
    report("stereo modes exact, aligned mid error " + std::to_string(error));
}

void test_reference_cancel() {
    constexpr int rate = 16000;
    // A music-like reference: changing chords over coloured noise, 20 s long.
    auto reference = noise(rate, 20, 0.15, 11);
    float state = 0;
    for (auto& sample : reference) {
        state = 0.7F * state + 0.3F * sample;
        sample = state * 2;
    }
    for (int note = 0; note < 40; ++note) {
        const auto hz = 180.0 + 37.0 * ((note * 7) % 13);
        add(reference, sine(rate, 0.5, hz, 0.15), at(note * 0.5, rate));
        add(reference, sine(rate, 0.5, hz * 1.5, 0.1), at(note * 0.5, rate));
    }
    // The selection starts at 5 s of the track; the reference is heard 0.137 s later in it, attenuated, with an echo.
    constexpr double seconds = 8;
    const auto offset = at(5 + 0.137, rate);
    std::vector<float> copy(at(seconds, rate), 0.0F);
    for (std::size_t i = 0; i < copy.size(); ++i) {
        copy[i] = 0.5F * reference[offset + i] + (offset + i >= 37 ? 0.2F * reference[offset + i - 37] : 0.0F);
    }
    // The other signal: a voice-like modulated noise and a steady tone, about 10 dB below the reference copy.
    auto other = noise(rate, seconds, 0.04, 23);
    for (std::size_t i = 0; i < other.size(); ++i) {
        other[i] *= static_cast<float>(std::abs(std::sin(2 * std::numbers::pi * 3.0 * static_cast<double>(i) / rate)));
    }
    add(other, sine(rate, seconds, 523, 0.03));
    auto input = copy;
    add(input, other);

    auto call = request(plugin("cy.reference_cancel"), input, rate, {}, at(5, rate));
    call.reference = PluginAudio{AudioView{reference, rate, 1}, 0, 1};
    const auto output = run(call, "cy.reference_cancel");
    const auto residue = difference(output, other);
    const auto drop = rms_db(copy, rate, 1, seconds) - rms_db(residue, rate, 1, seconds);
    const auto kept = tone_db(output, rate, 523, 1, seconds) - tone_db(other, rate, 523, 1, seconds);
    require(drop > 10, "reference_cancel: reference lowered by only " + number_text(drop) + " dB");
    require(std::abs(kept) < 1, "reference_cancel: other signal changed by " + number_text(kept) + " dB");
    report("reference cancellation -" + number_text(drop) + " dB, other signal " + number_text(kept) + " dB");

    // A selection longer than one processing chunk (2^21 samples): the chunks and their cross-fade cancel as well.
    constexpr int slow_rate = 8000;
    constexpr double long_seconds = 275;
    const auto long_reference = noise(slow_rate, long_seconds + 1, 0.2, 31);
    std::vector<float> long_copy(at(long_seconds, slow_rate));
    for (std::size_t i = 0; i < long_copy.size(); ++i) long_copy[i] = 0.5F * long_reference[i + 400];
    auto long_input = long_copy;
    const auto long_other = noise(slow_rate, long_seconds, 0.02, 37);
    add(long_input, long_other);
    auto long_call = request(plugin("cy.reference_cancel"), long_input, slow_rate,
        values({{"taps", 64.0}, {"max_offset_s", 1.0}}));
    long_call.reference = PluginAudio{AudioView{long_reference, slow_rate, 1}, 0, 1};
    const auto long_output = run(long_call, "cy.reference_cancel");
    const auto long_residue = difference(long_output, long_other);
    const auto boundary = std::size_t{1} << 21;
    const auto boundary_drop = 20 * std::log10(rms(std::span(long_copy).subspan(boundary - 4000, 30000))
        / std::max(rms(std::span(long_residue).subspan(boundary - 4000, 30000)), 1e-12));
    const auto long_drop = 20 * std::log10(rms(long_copy) / std::max(rms(long_residue), 1e-12));
    require(long_drop > 15 && boundary_drop > 15, "reference_cancel: chunked cancellation lowered the reference by only "
        + number_text(long_drop) + " dB (" + number_text(boundary_drop) + " dB at the chunk boundary)");
    report("reference cancellation over chunks -" + number_text(long_drop) + " dB, at the boundary -" + number_text(boundary_drop) + " dB");
}

void test_spectral_region() {
    constexpr int rate = 48000;
    auto input = sine(rate, 3, 1000, 0.3);
    add(input, sine(rate, 3, 5000, 0.3));
    const std::uint64_t first = 96000;
    const auto region_request = [&](const std::string& mode, FrequencyBand band) {
        auto result = request(plugin("cy.spectral_region"), input, rate, values({{"mode", mode}}), first);
        result.regions.push_back({FrameRange{first + at(0.5, rate), first + at(2.5, rate)}, band});
        return result;
    };
    const auto kept = run(region_request("keep", {500, 1500}), "cy.spectral_region");
    const auto outside = tone_db(input, rate, 5000, 1, 2) - tone_db(kept, rate, 5000, 1, 2);
    const auto inside = tone_db(kept, rate, 1000, 1, 2) - tone_db(input, rate, 1000, 1, 2);
    const auto before_region = rms_db(input, rate, 0, 0.4) - rms_db(kept, rate, 0, 0.4);
    require(outside > 40, "spectral_region: keep left the outside tone at -" + number_text(outside) + " dB");
    require(std::abs(inside) < 1, "spectral_region: keep changed the inside tone by " + number_text(inside) + " dB");
    require(before_region > 40, "spectral_region: keep left audio before the region");

    const auto removed = run(region_request("remove", {500, 1500}), "cy.spectral_region");
    const auto removed_inside = tone_db(input, rate, 1000, 1, 2) - tone_db(removed, rate, 1000, 1, 2);
    const auto removed_outside = tone_db(removed, rate, 5000, 1, 2) - tone_db(input, rate, 5000, 1, 2);
    require(removed_inside > 40 && std::abs(removed_outside) < 1, "spectral_region: remove mode failed");

    auto everything = request(plugin("cy.spectral_region"), input, rate, {}, first);
    everything.regions.push_back({FrameRange{0, first + input.size() + 100000}, FrequencyBand{0, 30000}});
    const auto identity = run(everything, "cy.spectral_region");
    const auto error = peak(difference(identity, input));
    require(error < 1e-4, "spectral_region: full region is not an identity (" + std::to_string(error) + ")");
    report("spectral selection outside -" + number_text(outside) + " dB, inside " + number_text(inside) + " dB, remove -"
        + number_text(removed_inside) + " dB, identity error " + std::to_string(error));
}

void test_hpss() {
    constexpr int rate = 48000;
    const auto tone = sine(rate, 4, 440, 0.2);
    std::vector<float> clicks(tone.size(), 0.0F);
    std::vector<std::size_t> positions;
    for (auto i = at(0.5, rate); i + at(0.5, rate) < clicks.size(); i += at(0.25, rate)) {
        clicks[i] = 0.9F;
        positions.push_back(i);
    }
    auto input = tone;
    add(input, clicks);
    const auto click_peak = [&](const std::vector<float>& signal) {
        double result = 0;
        for (const auto position : positions) {
            for (auto i = position - 100; i < position + 100; ++i) {
                result = std::max(result, std::abs(static_cast<double>(signal[i] - tone[i])));
            }
        }
        return result;
    };
    const auto harmonic = run("cy.hpss", input, rate);
    const auto percussive = run("cy.hpss", input, rate, values({{"output", std::string("percussive")}}));
    const auto harmonic_tone = tone_db(harmonic, rate, 440, 1, 3.5) - tone_db(input, rate, 440, 1, 3.5);
    const auto percussive_tone = tone_db(input, rate, 440, 1, 3.5) - tone_db(percussive, rate, 440, 1, 3.5);
    const auto harmonic_clicks = click_peak(harmonic);
    double percussive_clicks = 0;
    for (const auto position : positions) percussive_clicks = std::max(percussive_clicks, std::abs(static_cast<double>(percussive[position])));
    require(std::abs(harmonic_tone) < 2, "hpss: harmonic part changed the tone by " + number_text(harmonic_tone) + " dB");
    require(percussive_tone > 10, "hpss: percussive part keeps the tone (-" + number_text(percussive_tone) + " dB)");
    require(harmonic_clicks < 0.3, "hpss: harmonic part keeps clicks (" + number_text(harmonic_clicks) + ")");
    require(percussive_clicks > 0.3, "hpss: percussive part lost the clicks (" + number_text(percussive_clicks) + ")");
    const auto long_tone = sine(rate, 23, 440, 0.2);
    const auto long_harmonic = run("cy.hpss", long_tone, rate);
    const auto edge = peak(difference(std::span(long_harmonic).subspan((1U << 20) - 4096, 8192),
        std::span(long_tone).subspan((1U << 20) - 4096, 8192)));
    require(edge < 0.01, "hpss: discontinuity at a chunk boundary (" + number_text(edge) + ")");
    report("hpss tone in harmonic " + number_text(harmonic_tone) + " dB, in percussive -" + number_text(percussive_tone)
        + " dB, click residue " + number_text(harmonic_clicks) + ", click peak " + number_text(percussive_clicks));
}

// Very short and silent inputs pass through every processor without error, deterministically.
void test_edge_cases() {
    constexpr int rate = 48000;
    const auto short_input = sine(rate, 0.002, 1000, 0.3);
    const auto silence = std::vector<float>(at(1, rate), 0.0F);
    for (const auto* id : {"cy.dehum", "cy.denoise", "cy.equalizer", "cy.dynamics", "cy.declick", "cy.declip", "cy.stereo",
             "cy.reference_cancel", "cy.spectral_region", "cy.hpss"}) {
        for (const auto* samples : {&short_input, &silence}) {
            auto call = request(plugin(id), *samples, rate);
            if (std::string_view(id) == "cy.reference_cancel") call.reference = PluginAudio{AudioView{silence, rate, 1}, 0, 1};
            if (std::string_view(id) == "cy.spectral_region") call.regions.push_back({FrameRange{0, 100}, FrequencyBand{100, 2000}});
            const auto first = run(call, id);
            const auto second = run(call, id);
            require(first == second, std::string(id) + ": not deterministic");
        }
    }
    bool refused = false;
    try {
        static_cast<void>(run(request(plugin("cy.reference_cancel"), silence, rate), "cy.reference_cancel"));
    } catch (const Error& error) {
        refused = error.code() == ErrorCode::invalid_argument;
    }
    require(refused, "reference_cancel: missing reference accepted");
}

} // namespace

void run_restoration_tests() {
    test_dehum();
    test_denoise();
    test_equalizer();
    test_dynamics();
    test_declick();
    test_declip();
    test_stereo();
    test_reference_cancel();
    test_spectral_region();
    test_hpss();
    test_edge_cases();
}

} // namespace cy::audio::tools::test
