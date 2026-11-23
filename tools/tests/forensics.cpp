#include "support.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <numbers>
#include <random>
#include <string>
#include <vector>

namespace cy::audio::tools::test {
namespace {

std::string text(double value) {
    return std::to_string(value);
}

struct Section {
    double b0{}, b1{}, b2{}, a1{}, a2{};
    double x1{}, x2{}, y1{}, y2{};
    float process(float input) {
        const double x = input;
        const auto y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        return static_cast<float>(y);
    }
};

enum class Shape { high_pass, band_pass };

Section section(Shape shape, double hz, double q, int rate) {
    const auto w = 2 * std::numbers::pi * hz / rate;
    const auto alpha = std::sin(w) / (2 * q);
    const auto c = std::cos(w);
    const auto a0 = 1 + alpha;
    Section result;
    if (shape == Shape::high_pass) {
        result.b0 = (1 + c) / 2 / a0;
        result.b1 = -(1 + c) / a0;
        result.b2 = result.b0;
    } else {
        result.b0 = alpha / a0;
        result.b1 = 0;
        result.b2 = -alpha / a0;
    }
    result.a1 = -2 * c / a0;
    result.a2 = (1 - alpha) / a0;
    return result;
}

std::vector<float> filtered(std::vector<float> samples, Section filter) {
    for (auto& sample : samples) sample = filter.process(sample);
    return samples;
}

// Windowed-sinc (Blackman) low-pass.
std::vector<float> low_pass(const std::vector<float>& input, double hz, int rate, int taps = 511) {
    std::vector<double> kernel(static_cast<std::size_t>(taps));
    const auto middle = (taps - 1) / 2;
    const auto fc = hz / rate;
    double sum = 0;
    for (int i = 0; i < taps; ++i) {
        const auto n = i - middle;
        const auto sinc = n == 0 ? 2 * fc : std::sin(2 * std::numbers::pi * fc * n) / (std::numbers::pi * n);
        const auto blackman = 0.42 - 0.5 * std::cos(2 * std::numbers::pi * i / (taps - 1)) + 0.08 * std::cos(4 * std::numbers::pi * i / (taps - 1));
        kernel[static_cast<std::size_t>(i)] = sinc * blackman;
        sum += kernel[static_cast<std::size_t>(i)];
    }
    for (auto& value : kernel) value /= sum;
    std::vector<float> output(input.size(), 0.0F);
    for (std::size_t i = 0; i < input.size(); ++i) {
        double acc = 0;
        for (int k = 0; k < taps; ++k) {
            const auto index = static_cast<std::int64_t>(i) - k + middle;
            if (index >= 0 && index < static_cast<std::int64_t>(input.size())) acc += kernel[static_cast<std::size_t>(k)] * input[static_cast<std::size_t>(index)];
        }
        output[i] = static_cast<float>(acc);
    }
    return output;
}

// Signal made of MDCT frames (sine window, hop n) starting at `offset`, with coarsely quantised coefficients
// below `top_hz`, rounded to 16 bits: a stand-in for decoded lossy audio.
std::vector<float> mdct_coded(int rate, double duration, std::size_t n, std::size_t offset, double top_hz, unsigned seed) {
    const auto length = static_cast<std::size_t>(duration * rate);
    std::vector<double> output(length, 0.0);
    std::vector<double> window(2 * n);
    for (std::size_t i = 0; i < 2 * n; ++i) window[i] = std::sin(std::numbers::pi * (static_cast<double>(i) + 0.5) / (2.0 * static_cast<double>(n)));
    const auto top = std::min(n, static_cast<std::size_t>(top_hz / (rate / (2.0 * static_cast<double>(n)))));
    std::vector<double> table(2 * n * top);
    const auto n0 = 0.5 + static_cast<double>(n) / 2;
    for (std::size_t i = 0; i < 2 * n; ++i) {
        for (std::size_t k = 0; k < top; ++k) {
            table[i * top + k] = std::cos(std::numbers::pi / static_cast<double>(n) * (static_cast<double>(i) + n0) * (static_cast<double>(k) + 0.5));
        }
    }
    std::mt19937 generator(seed);
    std::normal_distribution<double> normal(0.0, 1.0);
    const auto scale = std::sqrt(2.0 / static_cast<double>(n));
    std::vector<std::pair<std::size_t, double>> coefficients;
    for (std::size_t frame = 0; offset + frame * n + 2 * n <= length; ++frame) {
        const auto gain = 0.03 * (0.3 + std::abs(std::sin(static_cast<double>(frame) / 9.0)));
        coefficients.clear();
        for (std::size_t k = 0; k < top; ++k) {
            const auto envelope = gain / (1.0 + static_cast<double>(k) / 40.0);
            const auto step = 1.7 * envelope;
            const auto quantised = step * std::round(normal(generator) * envelope / step);
            if (quantised != 0) coefficients.emplace_back(k, quantised);
        }
        const auto start = offset + frame * n;
        for (std::size_t i = 0; i < 2 * n; ++i) {
            double sum = 0;
            for (const auto& [k, value] : coefficients) sum += value * table[i * top + k];
            output[start + i] += scale * window[i] * sum;
        }
    }
    std::vector<float> result(length);
    for (std::size_t i = 0; i < length; ++i) result[i] = static_cast<float>(std::round(output[i] * 32768.0) / 32768.0);
    return result;
}

double elapsed_ms(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void test_compression_history() {
    const auto& analyzer = plugin("cy.compression_history");
    Context context;
    constexpr int rate = 44100;

    const auto coded = mdct_coded(rate, 8, 576, 123, 16000, 11);
    auto start = std::chrono::steady_clock::now();
    const auto result = analyzer.analyze(request(analyzer, coded, rate), context);
    const auto coded_ms = elapsed_ms(start);
    require(metric(result, "mp3_grid_detected").value == 1, "compression_history: MP3 grid not detected, score " + text(metric(result, "mp3_grid_score").value));
    require(metric(result, "mp3_grid_offset").value == 123, "compression_history: MP3 grid offset " + text(metric(result, "mp3_grid_offset").value));
    require(metric(result, "mp3_grid_score").value > 20, "compression_history: weak MP3 grid score");
    const auto repeated = analyzer.analyze(request(analyzer, coded, rate), context);
    require(repeated == result, "compression_history: result not deterministic");
    // Absolute phase for a selection that starts at track frame 1000.
    const auto shifted = analyzer.analyze(request(analyzer, coded, rate, {}, 1000), context);
    require(metric(shifted, "mp3_grid_offset").value == (1000 + 123) % 576, "compression_history: absolute grid phase");

    const auto aac = mdct_coded(rate, 6, 1024, 300, 16000, 12);
    start = std::chrono::steady_clock::now();
    const auto aac_result = analyzer.analyze(request(analyzer, aac, rate, values({{"aac_grid", true}, {"mp3_grid", false}})), context);
    const auto aac_ms = elapsed_ms(start);
    require(metric(aac_result, "aac_grid_detected").value == 1, "compression_history: AAC grid not detected");
    require(metric(aac_result, "aac_grid_offset").value == 300, "compression_history: AAC grid offset " + text(metric(aac_result, "aac_grid_offset").value));

    const auto white = noise(rate, 30, 0.1, 5);
    start = std::chrono::steady_clock::now();
    const auto clean = analyzer.analyze(request(analyzer, white, rate), context);
    const auto noise_ms = elapsed_ms(start);
    require(metric(clean, "mp3_grid_detected").value == 0, "compression_history: white noise flagged, score " + text(metric(clean, "mp3_grid_score").value));
    require(metric(clean, "mp3_grid_score").value < 8, "compression_history: white noise score too high");
    require(metric(clean, "bandwidth_hz").value > 21000, "compression_history: white noise bandwidth");

    const auto limited = low_pass(noise(rate, 10, 0.2, 6), 16000, rate);
    const auto band = analyzer.analyze(request(analyzer, limited, rate, values({{"mp3_grid", false}})), context);
    const auto bandwidth = metric(band, "bandwidth_hz").value;
    require(std::abs(bandwidth - 16000) <= 500, "compression_history: bandwidth " + text(bandwidth));
    require(metric(band, "cutoff_drop_db").value >= 25, "compression_history: cutoff drop");
    std::cout << "compression_history: MP3 grid score " << metric(result, "mp3_grid_score").value << " (8 s, " << coded_ms << " ms), AAC score "
              << metric(aac_result, "aac_grid_score").value << " (6 s, " << aac_ms << " ms), noise score "
              << metric(clean, "mp3_grid_score").value << " (30 s, " << noise_ms << " ms), bandwidth " << bandwidth << " Hz\n";
}

// Speech-like bursts over a steady background.
std::vector<float> bursts(int rate, double duration, double background, unsigned seed) {
    std::mt19937 generator(seed);
    std::uniform_real_distribution<double> uniform(0.0, 1.0);
    std::vector<float> result(static_cast<std::size_t>(duration * rate), 0.0F);
    std::size_t position = 0;
    while (true) {
        position += static_cast<std::size_t>((0.05 + 0.15 * uniform(generator)) * rate);
        const auto length = static_cast<std::size_t>((0.1 + 0.25 * uniform(generator)) * rate);
        if (position + length >= result.size()) break;
        auto burst = noise(rate, static_cast<double>(length) / rate + 0.01, 1.0, static_cast<unsigned>(generator()));
        burst = filtered(std::move(burst), section(Shape::band_pass, 300 + 2700 * uniform(generator), 4, rate));
        burst = filtered(std::move(burst), section(Shape::band_pass, 500 + 2500 * uniform(generator), 3, rate));
        for (std::size_t i = 0; i < length; ++i) {
            const auto envelope = std::sin(std::numbers::pi * static_cast<double>(i) / static_cast<double>(length));
            result[position + i] += static_cast<float>(0.5 * envelope * burst[i]);
        }
        position += length;
    }
    if (background > 0) add(result, noise(rate, duration, background, seed + 1000));
    return result;
}

void test_noise_floor() {
    const auto& analyzer = plugin("cy.noise_floor");
    Context context;
    constexpr int rate = 16000;
    auto signal = bursts(rate, 20, 0, 21);
    auto background = noise(rate, 20, 0.001, 22);
    for (std::size_t i = background.size() / 2; i < background.size(); ++i) background[i] *= 3.1623F;
    add(signal, background);
    const auto result = analyzer.analyze(request(analyzer, signal, rate), context);
    require(metric(result, "change_count").value == 1, "noise_floor: expected one change, got " + text(metric(result, "change_count").value));
    const auto& event = result.events.front();
    const auto centre = static_cast<double>(event.frames.begin + event.frames.end) / 2 / rate;
    require(std::abs(centre - 10) <= 1, "noise_floor: change at " + text(centre) + " s");
    require(event.score >= 8 && event.score <= 12, "noise_floor: step size " + text(event.score));

    auto steady = bursts(rate, 20, 0.001, 23);
    const auto consistent = analyzer.analyze(request(analyzer, steady, rate), context);
    require(metric(consistent, "change_count").value == 0, "noise_floor: change reported on a steady background");
    require(std::abs(metric(consistent, "median_floor_dbfs").value + 60) < 3, "noise_floor: floor level " + text(metric(consistent, "median_floor_dbfs").value));
}

void test_duplicates() {
    const auto& analyzer = plugin("cy.duplicates");
    Context context;
    constexpr int rate = 16000;
    auto base = bursts(rate, 20, 0.002, 31);
    for (std::size_t i = 0; i < base.size(); ++i) {
        const auto t = static_cast<double>(i) / rate;
        base[i] += static_cast<float>(0.05 * std::sin(2 * std::numbers::pi * 50 * t) + 0.01 * std::sin(2 * std::numbers::pi * 100 * t));
    }
    const auto none = analyzer.analyze(request(analyzer, base, rate), context);
    require(none.events.empty(), "duplicates: repeat reported without a copy");

    auto edited = base;
    std::copy_n(base.begin() + 3 * rate, 2 * rate, edited.begin() + 12 * rate);
    const auto start = std::chrono::steady_clock::now();
    const auto result = analyzer.analyze(request(analyzer, edited, rate), context);
    const auto duration_ms = elapsed_ms(start);
    require(result.events.size() == 1, "duplicates: expected one repeat, got " + std::to_string(result.events.size()));
    const auto& event = result.events.front();
    const auto near = [](std::uint64_t frame, double expected) { return std::abs(static_cast<double>(frame) / rate - expected) <= 0.02; };
    require(near(event.frames.begin, 12) && near(event.frames.end, 14), "duplicates: copy at " + text(static_cast<double>(event.frames.begin) / rate)
        + " to " + text(static_cast<double>(event.frames.end) / rate));
    require(event.related && near(event.related->begin, 3) && near(event.related->end, 5), "duplicates: original passage");
    require(event.score > 0.95, "duplicates: similarity " + text(event.score));
    require(analyzer.analyze(request(analyzer, edited, rate), context) == result, "duplicates: result not deterministic");
    std::cout << "duplicates: copy " << static_cast<double>(event.frames.begin) / rate << " to " << static_cast<double>(event.frames.end) / rate
              << " s, original " << static_cast<double>(event.related->begin) / rate << " to " << static_cast<double>(event.related->end) / rate
              << " s, similarity " << event.score << " (20 s, " << duration_ms << " ms)\n";
}

void test_echo() {
    const auto& analyzer = plugin("cy.echo");
    Context context;
    constexpr int rate = 48000;
    const auto source = noise(rate, 10, 0.1, 41);
    const auto clean = analyzer.analyze(request(analyzer, source, rate), context);
    require(metric(clean, "echo_detected").value == 0, "echo: echo reported on noise, prominence " + text(metric(clean, "echo_prominence").value));
    auto echoed = source;
    add(echoed, source, static_cast<std::size_t>(0.075 * rate), 0.5F);
    const auto start = std::chrono::steady_clock::now();
    const auto result = analyzer.analyze(request(analyzer, echoed, rate), context);
    const auto duration_ms = elapsed_ms(start);
    require(metric(result, "echo_detected").value == 1, "echo: echo not detected");
    const auto delay = metric(result, "echo_delay_ms").value;
    require(std::abs(delay - 75) <= 1, "echo: delay " + text(delay));
    const auto strength = metric(result, "echo_strength").value;
    require(strength > 0.3 && strength < 0.7, "echo: strength " + text(strength));
    require(metric(result, "change_count").value == 0, "echo: change reported on a constant echo");
    // Two acoustics spliced: 75 ms then 150 ms.
    auto spliced = noise(rate, 24, 0.1, 42);
    const auto half = spliced.size() / 2;
    std::vector<float> first_half(spliced.begin(), spliced.begin() + static_cast<std::ptrdiff_t>(half));
    std::vector<float> second_half(spliced.begin() + static_cast<std::ptrdiff_t>(half), spliced.end());
    add(first_half, std::vector<float>(first_half), static_cast<std::size_t>(0.075 * rate), 0.5F);
    add(second_half, std::vector<float>(second_half), static_cast<std::size_t>(0.150 * rate), 0.5F);
    std::copy(first_half.begin(), first_half.end(), spliced.begin());
    std::copy(second_half.begin(), second_half.end(), spliced.begin() + static_cast<std::ptrdiff_t>(half));
    const auto splice = analyzer.analyze(request(analyzer, spliced, rate), context);
    require(!splice.events.empty(), "echo: no change reported at a splice of two acoustics");
    for (const auto& event : splice.events) {
        require(event.kind == "echo_change", "echo: unexpected event kind");
    }
    const auto& change = splice.events.front();
    const auto at = static_cast<double>(change.frames.begin) / rate;
    const auto until = static_cast<double>(change.frames.end) / rate;
    require((at <= 1 && std::abs(until - 12) <= 4) || (std::abs(at - 12) <= 4 && until >= 20), "echo: change at " + text(at) + " to " + text(until) + " s");
    std::cout << "echo: delay " << delay << " ms, strength " << strength << ", prominence " << metric(result, "echo_prominence").value
              << " (noise prominence " << metric(clean, "echo_prominence").value << ", 10 s, " << duration_ms << " ms), splice change "
              << at << " to " << until << " s: " << change.label << "\n";
}

void test_ltas() {
    const auto& analyzer = plugin("cy.ltas");
    Context context;
    constexpr int rate = 44100;
    const auto source = noise(rate, 10, 0.1, 51);
    const auto high_passed = filtered(source, section(Shape::high_pass, 500, std::numbers::sqrt2 / 2, rate));

    auto same = request(analyzer, source, rate);
    same.reference = PluginAudio{AudioView{source, rate, 1}, 0, 1};
    const auto identical = analyzer.analyze(same, context);
    require(metric(identical, "rms_difference_db").value < 0.5, "ltas: identical recordings differ");
    require(metric(identical, "correlation").value > 0.99, "ltas: identical recordings uncorrelated");

    auto different = request(analyzer, source, rate);
    different.reference = PluginAudio{AudioView{high_passed, rate, 1}, 0, 1};
    const auto compared = analyzer.analyze(different, context);
    require(metric(compared, "max_deviation_db").value > 10, "ltas: low-frequency difference " + text(metric(compared, "max_deviation_db").value));
    require(metric(compared, "max_deviation_hz").value < 300, "ltas: deviation at " + text(metric(compared, "max_deviation_hz").value));

    const auto alone = analyzer.analyze(request(analyzer, high_passed, rate, values({{"resolution", std::string("fine")}})), context);
    const auto low = metric(alone, "low_cutoff_hz").value;
    require(low > 200 && low < 400, "ltas: low cutoff " + text(low));
    const auto flat = analyzer.analyze(request(analyzer, source, rate), context);
    require(metric(flat, "low_cutoff_hz").value < 40, "ltas: white noise low cutoff");
    require(metric(flat, "high_cutoff_hz").value > 20000, "ltas: white noise high cutoff");

    // A reference at another sample rate is resampled.
    std::vector<float> slower(source.begin(), source.begin() + 5 * 48000 / 2);
    auto resampled = request(analyzer, source, rate);
    resampled.reference = PluginAudio{AudioView{slower, 48000, 1}, 0, 1};
    const auto mixed = analyzer.analyze(resampled, context);
    require(metric(mixed, "rms_difference_db").value < 3, "ltas: resampled white noise differs by " + text(metric(mixed, "rms_difference_db").value));
    std::cout << "ltas: high-pass deviation " << metric(compared, "max_deviation_db").value << " dB at " << metric(compared, "max_deviation_hz").value
              << " Hz, low cutoff " << low << " Hz\n";
}

void test_short_inputs() {
    Context context;
    const std::vector<float> tiny(100, 0.1F);
    for (const auto* id : {"cy.compression_history", "cy.noise_floor", "cy.duplicates", "cy.echo", "cy.ltas"}) {
        const auto& analyzer = plugin(id);
        try {
            const auto result = analyzer.analyze(request(analyzer, tiny, 8000), context);
            require(!result.summary.empty(), std::string(id) + ": empty summary on a short input");
        } catch (const Error& error) {
            require(error.code() == ErrorCode::invalid_argument, std::string(id) + ": unexpected error on a short input");
        }
    }
}

} // namespace

void run_forensics_tests() {
    test_short_inputs();
    test_ltas();
    test_echo();
    test_noise_floor();
    test_duplicates();
    test_compression_history();
}

} // namespace cy::audio::tools::test
