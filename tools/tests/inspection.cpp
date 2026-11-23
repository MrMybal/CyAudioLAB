#include "support.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>

namespace cy::audio::tools::test {
namespace {

using Bytes = std::vector<std::uint8_t>;

std::string text(double value) {
    return std::to_string(value);
}

double frame_seconds(std::uint64_t frames, int rate) {
    return static_cast<double>(frames) / rate;
}

bool near(double value, double expected, double tolerance) {
    return std::abs(value - expected) <= tolerance;
}

void expect_invalid(const std::function<void()>& call, const std::string& message) {
    try {
        call();
    } catch (const Error& error) {
        require(error.code() == ErrorCode::invalid_argument, message + ": wrong error code");
        return;
    }
    throw std::runtime_error(message + ": no error");
}

bool has_note(const PluginResult& result, std::string_view part) {
    return std::any_of(result.notes.begin(), result.notes.end(),
        [&](const std::string& note) { return note.find(part) != std::string::npos; });
}

bool has_metric(const PluginResult& result, std::string_view id) {
    return std::any_of(result.metrics.begin(), result.metrics.end(), [&](const PluginMetric& item) { return item.id == id; });
}

void check_bounds(const PluginResult& result, const std::string& name) {
    require(result.events.size() <= 500, name + ": too many events");
    for (const auto& series : result.series) {
        require(series.x.size() == series.y.size(), name + ": series sizes differ");
        require(series.x.size() <= 4000, name + ": series too long");
    }
    for (const auto& table : result.tables) require(table.rows.size() <= 1000, name + ": table too long");
    for (const auto& item : result.metrics) require(std::isfinite(item.value), name + ": non-finite metric " + item.id);
    require(!result.summary.empty(), name + ": empty summary");
}

// Two-pole resonators in cascade, excited by the given source.
std::vector<float> resonate(std::vector<float> source, int rate, std::initializer_list<std::pair<double, double>> formants) {
    for (const auto& [hz, bandwidth] : formants) {
        const auto radius = std::exp(-std::numbers::pi * bandwidth / rate);
        const auto a1 = 2 * radius * std::cos(2 * std::numbers::pi * hz / rate);
        const auto a2 = -radius * radius;
        double y1 = 0;
        double y2 = 0;
        for (auto& sample : source) {
            const auto y = sample + a1 * y1 + a2 * y2;
            y2 = y1;
            y1 = y;
            sample = static_cast<float>(y);
        }
    }
    float peak = 0;
    for (const auto sample : source) peak = std::max(peak, std::abs(sample));
    if (peak > 0) {
        for (auto& sample : source) sample *= 0.3F / peak;
    }
    return source;
}

std::vector<float> vowel(int rate, double seconds, double pitch) {
    std::vector<float> pulses(static_cast<std::size_t>(seconds * rate));
    for (double t = 0; t < static_cast<double>(pulses.size()); t += rate / pitch) {
        pulses[static_cast<std::size_t>(t)] = 1.0F;
    }
    return resonate(std::move(pulses), rate, {{700, 60}, {1220, 70}, {2600, 110}});
}

PluginRequest interleaved_request(const Plugin& plugin, const std::vector<float>& samples, int rate, int channels,
    const PluginParameters& values = {}) {
    PluginRequest result;
    result.input = {AudioView{samples, rate, channels}, 0, channels};
    result.parameters = resolve_parameters(plugin.descriptor(), values);
    return result;
}

// ------------------------------------------------------------------ Container helpers
void put_le(Bytes& out, std::uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}
void put_be(Bytes& out, std::uint64_t value, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}
void put(Bytes& out, std::string_view data) {
    out.insert(out.end(), data.begin(), data.end());
}
Bytes riff_chunk(std::string_view id, const Bytes& payload) {
    Bytes out;
    put(out, id);
    put_le(out, payload.size(), 4);
    out.insert(out.end(), payload.begin(), payload.end());
    if (payload.size() & 1) out.push_back(0);
    return out;
}
Bytes atom(std::string_view type, const Bytes& payload) {
    Bytes out;
    put_be(out, payload.size() + 8, 4);
    put(out, type);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}
Bytes join(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const auto& part : parts) out.insert(out.end(), part.begin(), part.end());
    return out;
}

std::filesystem::path write_file(const std::string& name, const Bytes& data) {
    const auto path = std::filesystem::temp_directory_path() / ("cyal_inspection_" + name);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return path;
}

PluginResult inspect(const Bytes& data, const std::string& name) {
    const auto path = write_file(name, data);
    const auto& plugin = test::plugin("cy.container");
    PluginRequest request;
    request.file = path;
    request.parameters = resolve_parameters(plugin.descriptor());
    Context context;
    auto result = plugin.analyze(request, context);
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    check_bounds(result, "container " + name);
    return result;
}

Bytes wave_file() {
    Bytes fmt;
    put_le(fmt, 1, 2);
    put_le(fmt, 1, 2);
    put_le(fmt, 48000, 4);
    put_le(fmt, 96000, 4);
    put_le(fmt, 2, 2);
    put_le(fmt, 16, 2);
    Bytes info;
    put(info, "INFO");
    Bytes software;
    put(software, "Lavf58.76.100");
    software.push_back(0);
    const auto isft = riff_chunk("ISFT", software);
    info.insert(info.end(), isft.begin(), isft.end());
    Bytes data(9600, 0);
    const auto body = join({riff_chunk("fmt ", fmt), riff_chunk("LIST", info), riff_chunk("data", data)});
    Bytes out;
    put(out, "RIFF");
    put_le(out, body.size() + 4, 4);
    put(out, "WAVE");
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

void test_container() {
    // WAVE with LIST/INFO and 7 trailing bytes.
    auto wave = wave_file();
    put(wave, "garbage");
    const auto result = inspect(wave, "trailing.wav");
    require(metric(result, "trailing_bytes").value == 7, "container: trailing bytes " + text(metric(result, "trailing_bytes").value));
    require(metric(result, "unknown_elements").value == 0, "container: unknown WAVE elements");
    require(metric(result, "elements").value >= 5, "container: WAVE elements");
    require(has_note(result, "FFmpeg"), "container: ISFT software note");
    require(has_note(result, "Trailing data"), "container: trailing note");
    const auto& rows = result.tables.front().rows;
    require(std::any_of(rows.begin(), rows.end(), [](const auto& row) { return row[2].find("ISFT") != std::string::npos
        && row[3].find("Lavf58.76.100") != std::string::npos; }), "container: ISFT row");

    // Truncated WAVE and garbage must not throw.
    const Bytes truncated(wave.begin(), wave.begin() + 60);
    const auto cut = inspect(truncated, "truncated.wav");
    require(has_note(cut, "truncated"), "container: truncated WAVE note");
    Bytes garbage(1000);
    std::mt19937 generator(7);
    for (auto& byte : garbage) byte = static_cast<std::uint8_t>(generator());
    const auto noise = inspect(garbage, "garbage.bin");
    require(metric(noise, "unknown_elements").value >= 1, "container: garbage unknown");
    static_cast<void>(inspect(Bytes{}, "empty.bin"));

    // Minimal MP4: ftyp, moov/mvhd, moov/udta/meta/hdlr, moov/udta/meta/ilst/(c)too, mdat.
    Bytes ftyp;
    put(ftyp, "M4A ");
    put_be(ftyp, 0, 4);
    put(ftyp, "M4A isom");
    Bytes mvhd(100, 0);
    const std::uint32_t created = 3786912000u; // 2024-01-01T00:00:00Z in the 1904 epoch.
    const std::uint32_t modified = created + 3600;
    for (int i = 0; i < 4; ++i) {
        mvhd[static_cast<std::size_t>(4 + i)] = static_cast<std::uint8_t>(created >> (24 - 8 * i));
        mvhd[static_cast<std::size_t>(8 + i)] = static_cast<std::uint8_t>(modified >> (24 - 8 * i));
    }
    mvhd[15] = 0xE8;
    mvhd[14] = 0x03; // Time scale 1000.
    mvhd[19] = 0x88;
    mvhd[18] = 0x13; // Duration 5000.
    Bytes hdlr(24, 0);
    std::memcpy(hdlr.data() + 8, "mdir", 4);
    std::memcpy(hdlr.data() + 12, "appl", 4);
    hdlr.push_back(0);
    Bytes data;
    put_be(data, 1, 4);
    put_be(data, 0, 4);
    put(data, "Lavf60.3.100");
    Bytes meta;
    put_be(meta, 0, 4);
    const auto meta_body = join({atom("hdlr", hdlr), atom("ilst", atom("\xA9too", atom("data", data)))});
    meta.insert(meta.end(), meta_body.begin(), meta_body.end());
    const auto mp4 = join({atom("ftyp", ftyp), atom("moov", join({atom("mvhd", mvhd), atom("udta", atom("meta", meta))})),
        atom("mdat", Bytes(8, 0))});
    const auto movie = inspect(mp4, "minimal.m4a");
    require(metric(movie, "trailing_bytes").value == 0, "container: MP4 trailing bytes");
    require(metric(movie, "unknown_elements").value == 0, "container: MP4 unknown atoms");
    require(metric(movie, "elements").value >= 9, "container: MP4 elements " + text(metric(movie, "elements").value));
    require(has_note(movie, "FFmpeg"), "container: (c)too note");
    require(has_note(movie, "differ"), "container: mvhd times note");
    require(has_note(movie, "2024-01-01T00:00:00Z"), "container: mvhd ISO time");
    const auto half = inspect(Bytes(mp4.begin(), mp4.begin() + static_cast<std::ptrdiff_t>(mp4.size() / 2)), "half.m4a");
    require(has_note(half, "extends past"), "container: truncated MP4 note");

    // MP3: ID3v2.3 with TSSE, ten MPEG-1 Layer III frames and an ID3v1 tag.
    Bytes frame_text;
    frame_text.push_back(0);
    put(frame_text, "Lavf58.29.100");
    Bytes id3_frames;
    put(id3_frames, "TSSE");
    put_be(id3_frames, frame_text.size(), 4);
    put_be(id3_frames, 0, 2);
    id3_frames.insert(id3_frames.end(), frame_text.begin(), frame_text.end());
    Bytes mp3;
    put(mp3, "ID3");
    mp3.push_back(3);
    mp3.push_back(0);
    mp3.push_back(0);
    const auto tag_size = id3_frames.size() + 20;
    for (int shift = 21; shift >= 0; shift -= 7) mp3.push_back(static_cast<std::uint8_t>((tag_size >> shift) & 0x7F));
    mp3.insert(mp3.end(), id3_frames.begin(), id3_frames.end());
    mp3.insert(mp3.end(), 20, 0);
    for (int i = 0; i < 10; ++i) {
        Bytes frame(417, 0);
        frame[0] = 0xFF;
        frame[1] = 0xFB;
        frame[2] = 0x90;
        frame[3] = 0x00;
        mp3.insert(mp3.end(), frame.begin(), frame.end());
    }
    Bytes v1(128, 0);
    std::memcpy(v1.data(), "TAGTitle", 8);
    mp3.insert(mp3.end(), v1.begin(), v1.end());
    const auto mpeg = inspect(mp3, "frames.mp3");
    require(metric(mpeg, "trailing_bytes").value == 0, "container: MP3 trailing bytes");
    require(metric(mpeg, "unknown_elements").value == 0, "container: MP3 unknown elements");
    require(has_note(mpeg, "FFmpeg"), "container: TSSE note");
    require(has_note(mpeg, "10 MPEG audio frames"), "container: MP3 frame count");
}

// ------------------------------------------------------------------ Signal plugins
void test_speech_activity() {
    constexpr int rate = 16000;
    auto signal = noise(rate, 6.0, 0.0005, 3);
    const std::array<std::pair<double, double>, 3> bursts{{{0.5, 1.3}, {2.2, 3.0}, {4.0, 5.2}}};
    for (const auto& [begin, end] : bursts) {
        auto speech = vowel(rate, end - begin, 130);
        const auto fade = static_cast<std::size_t>(0.005 * rate);
        for (std::size_t i = 0; i < fade; ++i) {
            const auto gain = static_cast<float>(i) / static_cast<float>(fade);
            speech[i] *= gain;
            speech[speech.size() - 1 - i] *= gain;
        }
        add(signal, speech, static_cast<std::size_t>(begin * rate));
    }
    const auto& plugin = test::plugin("cy.speech_activity");
    Context context;
    const auto result = plugin.analyze(request(plugin, signal, rate, {}, 1000), context);
    check_bounds(result, "speech_activity");
    require(metric(result, "segments").value == 3, "speech_activity: segments " + text(metric(result, "segments").value));
    require(result.events.size() == 3, "speech_activity: events");
    for (std::size_t i = 0; i < 3; ++i) {
        const auto begin = frame_seconds(result.events[i].frames.begin - 1000, rate);
        const auto end = frame_seconds(result.events[i].frames.end - 1000, rate);
        require(near(begin, bursts[i].first, 0.05) && near(end, bursts[i].second, 0.05),
            "speech_activity: boundaries " + text(begin) + " - " + text(end));
    }
    require(near(metric(result, "speech_seconds").value, 2.8, 0.15), "speech_activity: speech seconds");
    const auto again = plugin.analyze(request(plugin, signal, rate, {}, 1000), context);
    require(again.metrics == result.metrics && again.events == result.events, "speech_activity: not deterministic");
    std::cout << "  speech_activity:";
    for (const auto& event : result.events) {
        std::cout << " " << frame_seconds(event.frames.begin - 1000, rate) << "-" << frame_seconds(event.frames.end - 1000, rate);
    }
    std::cout << " s" << std::endl;
    expect_invalid([&] { static_cast<void>(plugin.analyze(request(plugin, noise(rate, 0.05, 0.01), rate), context)); },
        "speech_activity: short input");
}

void test_voice() {
    constexpr int rate = 48000;
    const auto signal = vowel(rate, 1.0, 120);
    const auto& plugin = test::plugin("cy.voice");
    Context context;
    const auto result = plugin.analyze(request(plugin, signal, rate), context);
    check_bounds(result, "voice");
    const auto f0 = metric(result, "f0_median_hz").value;
    const auto f1 = metric(result, "f1_median_hz").value;
    const auto f2 = metric(result, "f2_median_hz").value;
    require(near(f0, 120, 3), "voice: f0 " + text(f0));
    require(near(f1, 700, 0.15 * 700), "voice: F1 " + text(f1));
    require(near(f2, 1220, 0.15 * 1220), "voice: F2 " + text(f2));
    require(metric(result, "voiced_ratio").value > 80, "voice: voiced ratio");
    require(result.series.size() == 4 && result.series.front().display == SeriesDisplay::track, "voice: series");
    const auto silent = plugin.analyze(request(plugin, std::vector<float>(rate / 2, 0.0F), rate), context);
    require(!has_metric(silent, "f0_median_hz") && metric(silent, "voiced_ratio").value == 0, "voice: silence");
    std::cout << "  voice: f0 " << f0 << " Hz, F1 " << f1 << " Hz, F2 " << f2 << " Hz, F3 "
              << (has_metric(result, "f3_median_hz") ? metric(result, "f3_median_hz").value : 0.0) << " Hz\n";
}

void test_impulses() {
    constexpr int rate = 48000;
    auto signal = noise(rate, 5.0, 0.001, 5);
    const std::array<double, 5> times{0.5, 1.2003, 2.05, 3.1011, 4.0};
    for (std::size_t k = 0; k < times.size(); ++k) {
        auto burst = noise(rate, 0.1, 0.3, static_cast<unsigned>(11 + k));
        for (std::size_t i = 0; i < burst.size(); ++i) burst[i] *= static_cast<float>(std::exp(-static_cast<double>(i) / (0.01 * rate)));
        add(signal, burst, static_cast<std::size_t>(std::llround(times[k] * rate)));
    }
    const auto& plugin = test::plugin("cy.impulses");
    Context context;
    const auto result = plugin.analyze(request(plugin, signal, rate, {}, 480), context);
    check_bounds(result, "impulses");
    require(metric(result, "count").value == 5, "impulses: count " + text(metric(result, "count").value));
    for (std::size_t k = 0; k < times.size(); ++k) {
        const auto onset = frame_seconds(result.events[k].frames.begin - 480, rate);
        require(near(onset, times[k], 0.002), "impulses: onset " + text(onset));
    }
    const auto mean = metric(result, "mean_interval_s").value;
    require(near(mean, (times.back() - times.front()) / 4, 0.003), "impulses: mean interval " + text(mean));
    require(has_metric(result, "interval_regularity"), "impulses: regularity");
    require(metric(result, "max_peak_dbfs").value > -15, "impulses: peak");
    require(result.tables.front().rows.size() == 5, "impulses: table");
    double worst = 0;
    for (std::size_t k = 0; k < times.size(); ++k) {
        worst = std::max(worst, std::abs(frame_seconds(result.events[k].frames.begin - 480, rate) - times[k]));
    }
    std::cout << "  impulses: 5 events, worst onset error " << worst * 1000 << " ms, mean interval " << mean << " s" << std::endl;
}

void test_region_measure() {
    constexpr int rate = 48000;
    auto signal = noise(rate, 3.0, 0.01, 9);
    add(signal, sine(rate, 0.5, 2000, 0.2), static_cast<std::size_t>(rate));
    const auto& plugin = test::plugin("cy.region_measure");
    Context context;
    auto call = request(plugin, signal, rate);
    call.band = FrequencyBand{1500, 2500};
    call.regions.push_back({{static_cast<std::uint64_t>(rate), static_cast<std::uint64_t>(rate * 3 / 2)}, {1500, 2500}});
    const auto result = plugin.analyze(call, context);
    check_bounds(result, "region_measure");
    const auto peak = metric(result, "peak_hz").value;
    require(near(peak, 2000, 5), "region_measure: peak " + text(peak));
    require(near(metric(result, "duration_s").value, 0.5, 0.001), "region_measure: duration");
    const auto snr = metric(result, "snr_db").value;
    require(snr > 20, "region_measure: SNR " + text(snr));
    // A 0.2 sine is -17 dBFS RMS; the in-band noise adds little.
    require(near(metric(result, "energy_dbfs").value, 20 * std::log10(0.2 / std::sqrt(2.0)), 0.5), "region_measure: energy");
    require(metric(result, "bandwidth_hz").value < 50, "region_measure: bandwidth");
    // Band only: the whole input, no SNR.
    auto whole = request(plugin, signal, rate);
    whole.band = FrequencyBand{1500, 2500};
    const auto overall = plugin.analyze(whole, context);
    require(near(metric(overall, "duration_s").value, 3.0, 0.001) && !has_metric(overall, "snr_db"), "region_measure: whole input");
    std::cout << "  region_measure: peak " << peak << " Hz, SNR " << snr << " dB, energy " << metric(result, "energy_dbfs").value
              << " dBFS, bandwidth " << metric(result, "bandwidth_hz").value << " Hz" << std::endl;
}

void test_loudness() {
    constexpr int rate = 48000;
    const auto amplitude = std::pow(10.0, -23.0 / 20);
    const auto tone = sine(rate, 20.0, 1000, amplitude);
    std::vector<float> stereo(tone.size() * 2);
    for (std::size_t i = 0; i < tone.size(); ++i) stereo[2 * i] = stereo[2 * i + 1] = tone[i];
    const auto& plugin = test::plugin("cy.loudness");
    Context context;
    const auto result = plugin.analyze(interleaved_request(plugin, stereo, rate, 2), context);
    check_bounds(result, "loudness");
    // EBU Tech 3341 case 1: a stereo 1 kHz sine at -23 dBFS reads -23.0 LUFS.
    const auto integrated = metric(result, "integrated_lufs").value;
    require(near(integrated, -23, 0.5), "loudness: integrated " + text(integrated));
    require(near(metric(result, "max_short_term_lufs").value, -23, 0.5), "loudness: short-term");
    require(near(metric(result, "max_momentary_lufs").value, -23, 0.5), "loudness: momentary");
    require(near(metric(result, "true_peak_dbtp").value, -23, 0.3), "loudness: true peak");
    require(near(metric(result, "sample_peak_dbfs").value, -23, 0.1), "loudness: sample peak");
    require(metric(result, "loudness_range_lu").value < 0.5, "loudness: range");
    std::vector<float> three(tone.size() * 3);
    for (std::size_t i = 0; i < tone.size(); ++i) three[3 * i] = tone[i];
    const auto surround = plugin.analyze(interleaved_request(plugin, three, rate, 3), context);
    require(has_note(surround, "weighted 1.0"), "loudness: more than two channels");
    expect_invalid([&] { static_cast<void>(plugin.analyze(interleaved_request(plugin, std::vector<float>(2000), rate, 2), context)); },
        "loudness: short input");
    std::cout << "  loudness: integrated " << integrated << " LUFS, true peak " << metric(result, "true_peak_dbtp").value << " dBTP\n";
}

void test_stereo_field() {
    constexpr int rate = 48000;
    const auto left = noise(rate, 4.0, 0.1, 21);
    std::vector<float> delayed(left.size() * 2);
    std::vector<float> identical(left.size() * 2);
    for (std::size_t i = 0; i < left.size(); ++i) {
        delayed[2 * i] = left[i];
        delayed[2 * i + 1] = i >= 12 ? left[i - 12] : 0.0F;
        identical[2 * i] = identical[2 * i + 1] = left[i];
    }
    const auto& plugin = test::plugin("cy.stereo_field");
    Context context;
    const auto shifted = plugin.analyze(interleaved_request(plugin, delayed, rate, 2), context);
    check_bounds(shifted, "stereo_field");
    const auto delay = metric(shifted, "median_delay_ms").value * rate / 1000;
    require(near(delay, 12, 0.3), "stereo_field: delay " + text(delay) + " samples");
    require(metric(shifted, "dual_mono_ratio").value == 0, "stereo_field: no dual mono");
    const auto mono_pair = plugin.analyze(interleaved_request(plugin, identical, rate, 2), context);
    require(metric(mono_pair, "dual_mono_ratio").value == 100, "stereo_field: dual mono ratio");
    require(std::any_of(mono_pair.events.begin(), mono_pair.events.end(), [](const PluginEvent& e) { return e.kind == "dual_mono"; }),
        "stereo_field: dual mono event");
    require(near(metric(mono_pair, "median_delay_ms").value, 0, 1e-3), "stereo_field: zero delay");
    std::vector<float> inverted(identical);
    for (std::size_t i = 1; i < inverted.size(); i += 2) inverted[i] = -inverted[i];
    const auto flipped = plugin.analyze(interleaved_request(plugin, inverted, rate, 2), context);
    require(std::any_of(flipped.events.begin(), flipped.events.end(), [](const PluginEvent& e) { return e.kind == "polarity"; }),
        "stereo_field: polarity event");
    expect_invalid([&] { static_cast<void>(plugin.analyze(interleaved_request(plugin, left, rate, 1), context)); },
        "stereo_field: mono input");
    std::cout << "  stereo_field: delay " << delay << " samples, dual mono " << metric(mono_pair, "dual_mono_ratio").value
              << " %" << std::endl;
}

void test_tone() {
    constexpr int rate = 48000;
    auto signal = sine(rate, 2.0, 1000, 0.5);
    add(signal, sine(rate, 2.0, 2000, 0.005));
    const auto& plugin = test::plugin("cy.tone");
    Context context;
    const auto result = plugin.analyze(request(plugin, signal, rate), context);
    check_bounds(result, "tone");
    const auto frequency = metric(result, "frequency_hz").value;
    const auto thd = metric(result, "thd_percent").value;
    require(near(frequency, 1000, 0.1), "tone: frequency " + text(frequency));
    require(near(thd, 1.0, 0.05), "tone: THD " + text(thd));
    require(metric(result, "thd_n_percent").value >= thd - 1e-6, "tone: THD+N");
    require(near(metric(result, "level_dbfs").value, 20 * std::log10(0.5), 0.1), "tone: level");
    require(metric(result, "frequency_stability_hz").value < 0.05, "tone: stability");
    require(std::abs(metric(result, "drift_hz").value) < 0.05, "tone: drift");
    auto banded = request(plugin, signal, rate);
    banded.band = FrequencyBand{1500, 2500};
    const auto second = plugin.analyze(banded, context);
    require(near(metric(second, "frequency_hz").value, 2000, 0.1), "tone: band search");
    expect_invalid([&] { static_cast<void>(plugin.analyze(request(plugin, std::vector<float>(rate, 0.0F), rate), context)); },
        "tone: silence");
    const auto again = plugin.analyze(request(plugin, signal, rate), context);
    require(again.metrics == result.metrics, "tone: not deterministic");
    std::cout << "  tone: " << frequency << " Hz, THD " << thd << " %, THD+N " << metric(result, "thd_n_percent").value << " %\n";
}

} // namespace

void run_inspection_tests() {
    test_container();
    test_speech_activity();
    test_voice();
    test_impulses();
    test_region_measure();
    test_loudness();
    test_stereo_field();
    test_tone();
}

} // namespace cy::audio::tools::test
