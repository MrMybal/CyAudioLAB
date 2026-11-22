#include <cy_audio_lab/evidence.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numbers>
#include <numeric>

using namespace cy::audio;

namespace {

namespace fs = std::filesystem;
constexpr int sample_rate = 8000;
constexpr std::uint32_t total_frames = 16000;
constexpr FrameRange selection{1173, 12533};
constexpr FrameRange saturated{2033, 2045};
constexpr std::uint32_t lsb_frames = 12000;
constexpr FrameRange lsb_selection{11, 10011};

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<typename Function>
void fails_with(ErrorCode code, const Function& action) {
    try {
        action();
    } catch (const Error& error) {
        if (error.code() == code) return;
        throw;
    }
    throw std::runtime_error("Expected case operation to fail");
}

void write_le(std::ostream& output, std::uint32_t value, unsigned int length) {
    for (unsigned int i = 0; i < length; ++i) output.put(static_cast<char>((value >> (8 * i)) & 255));
}

void write_stereo_pcm16(const fs::path& path, std::uint32_t frames, const auto& sample_at) {
    const auto bytes = frames * 4;
    std::ofstream output(path, std::ios::binary);
    output << "RIFF";
    write_le(output, 36 + bytes, 4);
    output << "WAVEfmt ";
    write_le(output, 16, 4);
    write_le(output, 1, 2);
    write_le(output, 2, 2);
    write_le(output, sample_rate, 4);
    write_le(output, sample_rate * 4, 4);
    write_le(output, 4, 2);
    write_le(output, 16, 2);
    output << "data";
    write_le(output, bytes, 4);
    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        for (const auto sample : sample_at(frame)) write_le(output, static_cast<std::uint16_t>(sample), 2);
    }
    output.close();
    check(static_cast<bool>(output), "Cannot write stereo case source");
}

void write_source(const fs::path& path) {
    write_stereo_pcm16(path, total_frames, [](std::uint32_t frame) {
        const double phase = 2 * std::numbers::pi * frame / sample_rate;
        const bool quiet = frame >= 5000 && frame < 7500;
        const bool plateau = frame >= saturated.begin && frame < saturated.end;
        const auto left = quiet ? 0 : plateau ? 23500 : static_cast<int>(10000 * std::sin(500 * phase));
        const auto right = quiet || plateau ? 0 : static_cast<int>(3000 * std::sin(1000 * phase));
        return std::array{left, right};
    });
}

void record(const fs::path& directory) {
    fs::create_directories(directory / "media");
    const auto relative = fs::path("media") / u8"prise-\u00e9tude.wav";
    write_source(directory / relative);
    auto source = register_source(directory / relative);
    source.path = relative;
    CaseDocument document;
    document.title = "Reproduction check";
    document.sources.push_back(source);
    const AnalysisSlice slice{source.sha256, 0, selection, {ChannelMode::difference, 0, 1}};
    document.excerpts.push_back(export_case_excerpt(document, directory, slice, "clip-1", fs::path("clips") / "inspect.wav"));
    document.analyses.push_back(record_case_analysis(document, directory, slice, "stats", StatsSettings{0.625}, "clip-1"));
    document.analyses.push_back(record_case_analysis(document, directory, slice, "fft",
        FourierOptions{1024, 256, Window::hamming, SpectralScale::power_density}, "clip-1"));
    ScanOptions scan;
    scan.full_scale_threshold = 0.625;
    scan.minimum_full_scale_frames = 8;
    scan.scan_window_seconds = 0.04;
    scan.minimum_silence_seconds = 0.16;
    scan.silence_dbfs = -58;
    document.analyses.push_back(record_case_analysis(document, directory, slice, "markers", scan, "clip-1"));
    const auto manifest = directory / "case.json";
    save_case(manifest, document);
    save_case(manifest, document); // Repeated saves must leave a valid manifest.
    const auto html = render_html_report(document);
    check(html.find("Reproducible measurements") != std::string::npos && html.find("full_scale_threshold") != std::string::npos
        && html.find(document.excerpts.front().sha256) != std::string::npos, "HTML must display replay settings and excerpt hash");
    std::ofstream(directory / "report.html", std::ios::binary) << html;
    fails_with(ErrorCode::integrity, [&] { save_case(directory / relative, document); });
    fails_with(ErrorCode::invalid_argument, [&] {
        static_cast<void>(export_case_excerpt(document, directory, slice, "outside", fs::path("..") / "outside.wav"));
    });
    std::cout << "Saved three analyzer records and SHA-256 " << document.excerpts.front().sha256 << '\n';
}

void flip_byte(const fs::path& file, std::streamoff offset) {
    std::fstream data(file, std::ios::binary | std::ios::in | std::ios::out);
    data.seekg(offset);
    const auto previous = data.get();
    check(previous != std::char_traits<char>::eof(), "Cannot read mutation byte");
    data.seekp(offset);
    data.put(static_cast<char>(previous ^ 1));
    data.close();
    check(static_cast<bool>(data), "Cannot modify controlled fixture");
}

void write_lsb_source(const fs::path& path) {
    constexpr std::uint32_t data_bytes = lsb_frames * 8;
    constexpr std::array<unsigned char, 16> pcm_guid{1, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
    std::ofstream output(path, std::ios::binary);
    output << "RIFF";
    write_le(output, 60 + data_bytes, 4);
    output << "WAVEfmt ";
    write_le(output, 40, 4);
    write_le(output, 0xfffe, 2); // WAVE_FORMAT_EXTENSIBLE.
    write_le(output, 2, 2);
    write_le(output, sample_rate, 4);
    write_le(output, sample_rate * 8, 4);
    write_le(output, 8, 2);
    write_le(output, 32, 2); // Container width.
    write_le(output, 22, 2);
    write_le(output, 24, 2); // Significant PCM bits.
    write_le(output, 3, 4); // Front left and right.
    output.write(reinterpret_cast<const char*>(pcm_guid.data()), static_cast<std::streamsize>(pcm_guid.size()));
    output << "data";
    write_le(output, data_bytes, 4);
    for (std::uint32_t frame = 0; frame < lsb_frames; ++frame) {
        write_le(output, 0x10000000, 4);
        write_le(output, 0x20000000U | ((frame & 1U) << 8), 4);
    }
    output.close();
    check(static_cast<bool>(output), "Write a stereo 24-bit PCM fixture in 32-bit containers");
}

void record_lsb(const fs::path& directory) {
    fs::create_directories(directory);
    const fs::path relative{"lsb-pcm.wav"};
    write_lsb_source(directory / relative);
    auto source = register_source(directory / relative);
    source.path = relative;

    CaseDocument document;
    document.title = "LSB inspection replay";
    document.sources.push_back(source);
    document.lsb_inspections.push_back(record_case_lsb_inspection(document, directory, source.sha256, "selection", lsb_selection));
    document.lsb_inspections.push_back(record_case_lsb_inspection(document, directory, source.sha256, "whole"));
    document.lsb_inspections.push_back(record_case_lsb_inspection(document, directory, source.sha256, "empty", FrameRange{17, 17}));
    document.encoding_inspections.push_back(record_case_wave_inspection(document, directory, source.sha256, "container"));
    save_case(directory / "case.json", document);
}

void check_lsb(const WaveLsbReport& report, FrameRange expected) {
    check(report.bits_per_sample == 24 && report.frames.begin == expected.begin && report.frames.end == expected.end &&
        report.channels.size() == 2, "Preserve significant PCM depth, exact frame limits and both channels");
    const auto frames = expected.end - expected.begin;
    const auto& left = report.channels[0];
    const auto& right = report.channels[1];
    check(left.zero_bits == frames && left.one_bits == 0 && left.transitions == 0 &&
        left.chi_square_balance == static_cast<double>(frames), "Recover the fixed left-channel LSB distribution");
    check(right.zero_bits == frames / 2 && right.one_bits == frames / 2 && right.transitions == (frames ? frames - 1 : 0) &&
        right.chi_square_balance == 0, "Recover right-channel PCM LSB transitions across read batches");
}

void reopen_lsb(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    const auto& records = document.lsb_inspections;
    check(records.size() == 3, "Restore all LSB reports");
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 8") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip case schema v8");
    const auto html = render_html_report(document);
    check(html.find("PCM 24 valid bits") != std::string::npos && html.find("frames [11, 10011)") != std::string::npos &&
        html.find("Channel index") != std::string::npos && html.find("Zero bits") != std::string::npos &&
        html.find("One bits") != std::string::npos && html.find("Transitions") != std::string::npos &&
        html.find("&chi;<sup>2</sup> balance") != std::string::npos, "Render frame range, PCM depth and per-channel statistics in HTML");

    constexpr std::array expected{lsb_selection, FrameRange{0, lsb_frames}, FrameRange{17, 17}};
    for (std::size_t i = 0; i < records.size(); ++i) {
        check_lsb(records[i].report, expected[i]);
        const auto replay = replay_case_lsb_inspection(document, directory, records[i].id);
        check(replay.matches_recorded && replay.executed_with.revision == records[i].analyzer.revision,
            "Reread original PCM after moving and reopening the case");
        check_lsb(replay.report, expected[i]);
    }
    check(replay_case_encoding_inspection(document, directory, "container").matches_recorded,
        "Reopen the previous encoding report alongside LSB inspections");

    auto changed = document;
    --changed.lsb_inspections[0].report.channels[1].transitions;
    check(!replay_case_lsb_inspection(changed, directory, "selection").matches_recorded, "Detect a changed LSB measurement");
    changed = document;
    ++changed.lsb_inspections[0].report.channels[0].zero_bits;
    fails_with(ErrorCode::format, [&] { static_cast<void>(serialize_case(changed)); });

    const auto source = directory / document.sources.front().path;
    const auto wave = inspect_wave(source);
    const auto data = std::ranges::find(wave.chunks, "data", &RiffChunk::id);
    check(data != wave.chunks.end(), "Locate the original PCM samples");
    const auto byte = static_cast<std::streamoff>(data->data_offset + lsb_selection.begin * 8 + 5);
    flip_byte(source, byte);
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_lsb_inspection(document, directory, "selection")); });
    flip_byte(source, byte);
    std::cout << "Reopened a relocated case, reproduced stereo LSB statistics and rejected one changed PCM bit\n";
}

constexpr std::array<std::optional<double>, 8> enf_tones{49.79, 50.31, std::nullopt, 50.02, 50.52, 49.66, 50.18, 49.89};
constexpr std::uint32_t enf_begin = 137;
constexpr std::uint32_t enf_window = 3 * sample_rate;
constexpr std::uint32_t enf_hop = 13 * sample_rate / 4;
constexpr auto enf_end = static_cast<std::uint32_t>(enf_begin + (enf_tones.size() - 1) * enf_hop + enf_window);
constexpr CaseEnfOptions enf_options{{50.05, 1.125, 3, 3.24999, 9.5}, 5};

void write_enf_source(const fs::path& path) {
    constexpr std::uint32_t bytes = (enf_end + 43) * 2;
    std::ofstream output(path, std::ios::binary);
    output << "RIFF";
    write_le(output, 36 + bytes, 4);
    output << "WAVEfmt ";
    write_le(output, 16, 4);
    write_le(output, 1, 2);
    write_le(output, 1, 2);
    write_le(output, sample_rate, 4);
    write_le(output, sample_rate * 2, 4);
    write_le(output, 2, 2);
    write_le(output, 16, 2);
    output << "data";
    write_le(output, bytes, 4);
    for (std::uint32_t frame = 0; frame < bytes / 2; ++frame) {
        int sample = 0;
        if (frame >= enf_begin && frame < enf_end) {
            const auto position = (frame - enf_begin) % enf_hop;
            const auto frequency = enf_tones[(frame - enf_begin) / enf_hop];
            if (position < enf_window && frequency) {
                const double phase = 2 * std::numbers::pi * *frequency * position / sample_rate;
                sample = static_cast<int>(6000 * std::sin(phase));
            }
        }
        write_le(output, static_cast<std::uint16_t>(sample), 2);
    }
    output.close();
    check(static_cast<bool>(output), "Write a mono PCM fixture with known ENF frequencies and a blank window");
}

EnfReference enf_reference() {
    EnfReference reference{3.25, {50.44, 49.20, 50.82}};
    reference.frequencies_hz.insert(reference.frequencies_hz.end(), enf_tones.begin(), enf_tones.end());
    reference.frequencies_hz[3 + 2] = 49.44;
    reference.frequencies_hz[3 + 5] = std::nullopt;
    reference.frequencies_hz.insert(reference.frequencies_hz.end(), {50.81, 49.63, 50.24});
    return reference;
}

void record_enf(const fs::path& directory) {
    fs::create_directories(directory);
    const fs::path relative{"enf.wav"};
    write_enf_source(directory / relative);
    auto source = register_source(directory / relative);
    source.path = relative;
    CaseDocument document;
    document.title = "ENF replay";
    document.sources.push_back(source);
    const AnalysisSlice slice{source.sha256, 0, {enf_begin, enf_end}, {ChannelMode::single}};
    const auto reference = enf_reference();
    document.enf_analyses.push_back(record_case_enf(document, directory, slice, "enf", reference, enf_options));
    document.enf_analyses.push_back(record_case_enf(document, directory, slice, "short-reference", {3.25, {50, 50.2}}, enf_options));
    document.lsb_inspections.push_back(record_case_lsb_inspection(document, directory, source.sha256, "pcm", FrameRange{0, 32}));
    auto wrong_cadence = reference;
    wrong_cadence.cadence_seconds = enf_options.trace.hop_seconds;
    fails_with(ErrorCode::invalid_argument, [&] {
        static_cast<void>(record_case_enf(document, directory, slice, "wrong-cadence", wrong_cadence, enf_options));
    });
    save_case(directory / "case.json", document);
}

void check_enf_report(const EnfAnalysisReport& report) {
    check(report.sample_rate == sample_rate && report.hop_frames == enf_hop && report.trace.size() == enf_tones.size(),
        "Use the effective sample cadence for the entire ENF trace");
    for (std::size_t i = 0; i < enf_tones.size(); ++i) {
        const auto& point = report.trace[i];
        check(point.center_frame == enf_begin + enf_window / 2 + i * enf_hop, "Preserve each ENF point in source frames");
        check(point.frequency_hz.has_value() == enf_tones[i].has_value(), "Keep unavailable ENF frequencies absent");
        if (point.frequency_hz) {
            check(std::abs(*point.frequency_hz - *enf_tones[i]) < 0.015 && point.prominence_db >= enf_options.trace.minimum_prominence_db,
                "Recover the fixture's frequency within the expected precision");
        }
    }
    check(report.match && report.match->reference_offset == 3 && report.match->matched_points == 6 &&
        report.match->correlation > 0.99, "Recover the known offset and correlation with missing reference and trace points");
}

void reopen_enf(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    check(document.enf_analyses.size() == 2, "Restore the two recorded ENF analyses");
    const auto& saved = document.enf_analyses.front();
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 9") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip case schema v9");
    const auto html = render_html_report(document);
    check(html.find("ENF trace and reference comparison") != std::string::npos && html.find("center_frame") != std::string::npos &&
        html.find("minimum_prominence_db") != std::string::npos && html.find("Reference offset 3 points") != std::string::npos &&
        html.find("Inconclusive ENF comparison") != std::string::npos, "Render ENF settings, trace and comparison outcome");

    const auto& settings = saved.options.trace;
    const auto& expected = enf_options.trace;
    check(settings.nominal_hz == expected.nominal_hz && settings.search_radius_hz == expected.search_radius_hz &&
        settings.window_seconds == expected.window_seconds && settings.hop_seconds == expected.hop_seconds &&
        settings.minimum_prominence_db == expected.minimum_prominence_db && saved.options.minimum_points == enf_options.minimum_points,
        "Persist all ENF parameters exactly");
    const auto reference = enf_reference();
    check(saved.reference.cadence_seconds == reference.cadence_seconds && saved.reference.frequencies_hz == reference.frequencies_hz,
        "Reopen with the original reference values and gaps embedded in the dossier");
    check_enf_report(saved.report);
    const auto replay = replay_case_enf(document, directory, "enf");
    check(replay.matches_recorded && replay.executed_with.revision == saved.analyzer.revision, "Recompute ENF after relocating the case");
    check_enf_report(replay.report);
    const auto inconclusive = replay_case_enf(document, directory, "short-reference");
    check(inconclusive.matches_recorded && !inconclusive.report.match && !inconclusive.report.trace.empty(),
        "Reproduce an inconclusive match while retaining the trace");
    check(replay_case_lsb_inspection(document, directory, "pcm").matches_recorded, "Retain earlier analyses in schema v9");

    auto changed = document;
    auto& frequencies = changed.enf_analyses.front().reference.frequencies_hz;
    std::ranges::fill(frequencies, std::nullopt);
    const auto different = replay_case_enf(changed, directory, "enf");
    check(!different.matches_recorded && !different.report.match, "Recompute the match with the saved reference");
    changed = document;
    ++changed.enf_analyses.front().report.trace.front().center_frame;
    check(!replay_case_enf(changed, directory, "enf").matches_recorded, "Detect a one-frame difference in the trace");

    const auto source = directory / document.sources.front().path;
    flip_byte(source, 44 + enf_begin * 2);
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_enf(document, directory, "enf")); });
    flip_byte(source, 44 + enf_begin * 2);
    std::cout << "Reopened a relocated ENF case, reproduced source frame positions and reference offset 3, and rejected altered PCM\n";
}

struct DtmfFixtureTone {
    char symbol;
    std::uint32_t begin_window;
    std::uint32_t end_window;
    int low_hz;
    int high_hz;
};

constexpr std::array dtmf_tones{
    DtmfFixtureTone{'5', 2, 7, 770, 1336},
    DtmfFixtureTone{'5', 8, 12, 770, 1336},
    DtmfFixtureTone{'9', 13, 15, 852, 1477},
    DtmfFixtureTone{'#', 16, 20, 941, 1477},
    DtmfFixtureTone{'A', 22, 26, 697, 1633},
};
constexpr std::uint32_t dtmf_begin = 137;
constexpr std::uint32_t dtmf_window = 200;
constexpr std::uint32_t dtmf_end = dtmf_begin + 28 * dtmf_window + 37;
constexpr DtmfOptions dtmf_options{0.025, 3, 2e-8, 0.65, 0.20, 2.5};

void write_dtmf_source(const fs::path& path) {
    constexpr std::uint32_t bytes = (dtmf_end + 29) * 4;
    std::ofstream output(path, std::ios::binary);
    output << "RIFF";
    write_le(output, 36 + bytes, 4);
    output << "WAVEfmt ";
    write_le(output, 16, 4);
    write_le(output, 1, 2);
    write_le(output, 2, 2);
    write_le(output, sample_rate, 4);
    write_le(output, sample_rate * 4, 4);
    write_le(output, 4, 2);
    write_le(output, 16, 2);
    output << "data";
    write_le(output, bytes, 4);
    for (std::uint32_t frame = 0; frame < bytes / 4; ++frame) {
        int sample = 0;
        const auto tone = std::ranges::find_if(dtmf_tones, [frame](const DtmfFixtureTone& entry) {
            return frame >= dtmf_begin + entry.begin_window * dtmf_window && frame < dtmf_begin + entry.end_window * dtmf_window;
        });
        if (tone != dtmf_tones.end()) {
            const double phase = 2 * std::numbers::pi * (frame - dtmf_begin - tone->begin_window * dtmf_window) / sample_rate;
            sample = static_cast<int>(5000 * (std::sin(tone->low_hz * phase) + std::sin(tone->high_hz * phase)));
        }
        write_le(output, 0, 2);
        write_le(output, static_cast<std::uint16_t>(sample), 2);
    }
    output.close();
    check(static_cast<bool>(output), "Write known DTMF tones on the right channel");
}

void record_dtmf(const fs::path& directory) {
    fs::create_directories(directory);
    const fs::path relative{"dtmf.wav"};
    write_dtmf_source(directory / relative);
    auto source = register_source(directory / relative);
    source.path = relative;
    CaseDocument document;
    document.title = "DTMF replay";
    document.sources.push_back(source);
    AnalysisSlice slice{source.sha256, 0, {dtmf_begin, dtmf_end}, {ChannelMode::single, 1}};
    document.dtmf_analyses.push_back(record_case_dtmf(document, directory, slice, "tones", dtmf_options));
    slice.channel.channel = 0;
    document.dtmf_analyses.push_back(record_case_dtmf(document, directory, slice, "silent", dtmf_options));
    save_case(directory / "case.json", document);
}

void check_dtmf_report(const DtmfAnalysisReport& report) {
    constexpr std::array expected{dtmf_tones[0], dtmf_tones[1], dtmf_tones[3], dtmf_tones[4]};
    check(report.sample_rate == sample_rate && report.window_frames == dtmf_window && report.events.size() == expected.size(),
        "Recover the four qualifying DTMF events with the recorded window");
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto& event = report.events[i];
        const auto& tone = expected[i];
        check(event.symbol == tone.symbol && event.frames.begin == dtmf_begin + tone.begin_window * dtmf_window &&
            event.frames.end == dtmf_begin + tone.end_window * dtmf_window && event.pair_energy_fraction > 0.95 &&
            event.pair_energy_fraction <= 1, "Recover the expected symbol, original frame range and energy fraction");
    }
}

void reopen_dtmf(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    check(document.dtmf_analyses.size() == 2, "Restore both recorded DTMF analyses");
    const auto& saved = document.dtmf_analyses.front();
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 10") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip case schema v10");
    const auto html = render_html_report(document);
    check(html.find("DTMF detection") != std::string::npos && html.find("minimum_consecutive_windows") != std::string::npos &&
        html.find("End frame (exclusive)") != std::string::npos && html.find(">A</th><td>4537</td><td>5337</td>") != std::string::npos &&
        html.find("0 detected symbols") != std::string::npos, "Render DTMF settings, symbols, frame ranges and the empty result");

    const auto& options = saved.options;
    check(saved.slice.channel.mode == ChannelMode::single && saved.slice.channel.channel == 1 &&
        options.window_seconds == dtmf_options.window_seconds && options.minimum_consecutive_windows == dtmf_options.minimum_consecutive_windows &&
        options.minimum_mean_power == dtmf_options.minimum_mean_power &&
        options.minimum_pair_energy_fraction == dtmf_options.minimum_pair_energy_fraction &&
        options.minimum_group_power_ratio == dtmf_options.minimum_group_power_ratio &&
        options.minimum_peak_dominance_ratio == dtmf_options.minimum_peak_dominance_ratio, "Persist the channel and every DTMF setting");
    check_dtmf_report(saved.report);
    const auto replay = replay_case_dtmf(document, directory, "tones");
    check(replay.matches_recorded && replay.executed_with.revision == saved.analyzer.revision, "Recompute DTMF after relocating the case");
    check_dtmf_report(replay.report);
    const auto silent = replay_case_dtmf(document, directory, "silent");
    check(silent.matches_recorded && silent.report.events.empty(), "Reproduce the empty result for the silent channel");

    auto changed = document;
    changed.dtmf_analyses.front().options.minimum_consecutive_windows = 2;
    const auto shorter = replay_case_dtmf(changed, directory, "tones");
    check(!shorter.matches_recorded && shorter.report.events.size() == 5 && shorter.report.events[2].symbol == '9',
        "Apply the stored minimum length to short tones when replaying");
    changed = document;
    changed.dtmf_analyses.front().report.events.front().symbol = '4';
    check(!replay_case_dtmf(changed, directory, "tones").matches_recorded, "Detect a changed symbol");
    changed = document;
    changed.dtmf_analyses.front().report.events.front().frames.end -= dtmf_window;
    check(!replay_case_dtmf(changed, directory, "tones").matches_recorded, "Detect changed frame limits");

    const auto source = directory / document.sources.front().path;
    flip_byte(source, 44 + dtmf_begin * 4);
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_dtmf(document, directory, "tones")); });
    flip_byte(source, 44 + dtmf_begin * 4);
    std::cout << "Reopened a relocated DTMF case, reproduced 55#A with exact frame ranges, and rejected altered PCM\n";
}

constexpr FourierOptions spectrogram_fft{128, 48, Window::hamming, SpectralScale::power_density};
constexpr FourierOptions short_fft{128, 64, Window::blackman, SpectralScale::amplitude};
constexpr FrameRange short_spectrogram_range{1206, 1243};

void record_spectrogram(const fs::path& directory) {
    fs::create_directories(directory);
    const fs::path relative{"spectrogram.wav"};
    write_source(directory / relative);
    auto source = register_source(directory / relative);
    source.path = relative;
    CaseDocument document;
    document.title = "Spectrogram replay";
    document.sources.push_back(source);
    AnalysisSlice slice{source.sha256, 0, selection, {ChannelMode::single, 1}};
    document.excerpts.push_back(export_case_excerpt(document, directory, slice, "right", "excerpt.wav"));
    document.analyses.push_back(record_case_analysis(document, directory, slice, "spectrogram",
        SpectrogramSettings{spectrogram_fft}, "right"));
    slice.frames = short_spectrogram_range;
    document.analyses.push_back(record_case_analysis(document, directory, slice, "short", SpectrogramSettings{short_fft}));
    save_case(directory / "case.json", document);
}

void check_spectrogram(const Spectrogram& report, FrameRange range, const FourierOptions& fft) {
    check(report.settings == fft && report.scale == fft.scale &&
        report.bin_width_hz == static_cast<double>(sample_rate) / fft.window_size,
        "Keep the exact FFT settings, scale and spacing between frequency bands");
    const auto length = range.end - range.begin;
    const auto rows = 1 + (length > fft.window_size ? (length - fft.window_size) / fft.hop_size : 0);
    check(report.window_start_frames.size() == rows && report.bins_per_frame == fft.window_size / 2 + 1 &&
        report.bins.size() == rows * report.bins_per_frame, "Keep the full time-frequency matrix");
    for (std::size_t row = 0; row < rows; ++row) {
        check(report.window_start_frames[row] == range.begin + row * fft.hop_size, "Keep the absolute source frame of every window");
    }
}

void reopen_spectrogram(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    check(document.analyses.size() == 2 && document.excerpts.size() == 1, "Restore both spectrograms and the verified excerpt");
    const auto& saved = document.analyses.front();
    const auto& stored = std::get<Spectrogram>(saved.measurements);
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 11") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip schema v11 with the complete matrix");
    const auto html = render_html_report(document);
    check(html.find("window_size") != std::string::npos && html.find("first_window_start_frame") != std::string::npos &&
        html.find("bins_per_frame") != std::string::npos && html.find("bin_width_hz") != std::string::npos,
        "Render FFT settings and time-frequency dimensions in HTML");

    check(saved.slice.channel.channel == 1 && std::get<SpectrogramSettings>(saved.settings).fourier == spectrogram_fft,
        "Restore the selected channel and its exact FFT settings");
    check_spectrogram(stored, selection, spectrogram_fft);
    const auto first = std::span(stored.bins).first(stored.bins_per_frame);
    check(std::ranges::max_element(first) == first.begin() + 16 && first[16] > 0, "Locate the known 1 kHz tone in band 16");
    const auto silence = std::span(stored.bins).subspan(80 * stored.bins_per_frame, stored.bins_per_frame);
    check(std::ranges::all_of(silence, [](float value) { return value == 0; }), "Keep all frequency bands for the silent window");

    for (const auto input : {ReplayInput::source, ReplayInput::excerpt}) {
        const auto replay = replay_case_analysis(document, directory, "spectrogram", input);
        const auto& result = std::get<Spectrogram>(replay.measurements);
        check(replay.matches_recorded && replay.executed_with.revision == saved.analyzer.revision &&
            result.window_start_frames == stored.window_start_frames && result.bins == stored.bins,
            "Reproduce every frequency value and frame position from the relocated inputs");
    }
    const auto& saved_short = std::get<Spectrogram>(document.analyses[1].measurements);
    check_spectrogram(saved_short, short_spectrogram_range, short_fft);
    const auto replay_short = replay_case_analysis(document, directory, "short");
    check(replay_short.matches_recorded && std::get<Spectrogram>(replay_short.measurements).bins == saved_short.bins,
        "Reproduce a short amplitude spectrogram with one zero-padded window");

    auto changed = document;
    std::get<Spectrogram>(changed.analyses.front().measurements).bins[16] *= 2;
    check(!replay_case_analysis(changed, directory, "spectrogram").matches_recorded, "Detect a changed band value");
    const auto band_replay = replay_case(changed, directory);
    const auto band_analysis = std::ranges::find(band_replay.analyses, "spectrogram", &CaseAnalysisReplay::id);
    check(band_analysis != band_replay.analyses.end() && band_analysis->differences.size() == 1 &&
        band_analysis->differences.front().field == "bins[16]" && band_analysis->differences.front().tolerance,
        "Identify the modified spectral band by its exact index");
    changed = document;
    ++std::get<Spectrogram>(changed.analyses.front().measurements).window_start_frames.front();
    check(!replay_case_analysis(changed, directory, "spectrogram").matches_recorded, "Detect a changed window position");
    changed = document;
    std::get<Spectrogram>(changed.analyses.front().measurements).bins.pop_back();
    fails_with(ErrorCode::format, [&] { static_cast<void>(serialize_case(changed)); });

    const auto source = directory / document.sources.front().path;
    flip_byte(source, 44 + selection.begin * 4 + 2);
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_analysis(document, directory, "spectrogram")); });
    check(replay_case_analysis(document, directory, "spectrogram", ReplayInput::excerpt).matches_recorded,
        "Replay from the verified excerpt independently of the changed original");
    flip_byte(source, 44 + selection.begin * 4 + 2);
    std::cout << "Reopened a relocated spectrogram case, reproduced every frame and band from both inputs, and rejected altered PCM\n";
}

constexpr FrameRange waveform_range{2031, 2050};
constexpr FrameRange fine_waveform_range{2033, 2036};
constexpr WaveformSettings waveform_settings{5};

void record_waveform(const fs::path& directory) {
    fs::create_directories(directory);
    const fs::path relative{"waveform.wav"};
    write_source(directory / relative);
    auto source = register_source(directory / relative);
    source.path = relative;
    CaseDocument document;
    document.title = "Waveform replay";
    document.sources.push_back(source);
    AnalysisSlice slice{source.sha256, 0, waveform_range, {ChannelMode::single, 0}};
    document.excerpts.push_back(export_case_excerpt(document, directory, slice, "left", "excerpt.wav"));
    document.analyses.push_back(record_case_analysis(document, directory, slice, "overview", waveform_settings, "left"));
    slice.frames = fine_waveform_range;
    document.analyses.push_back(record_case_analysis(document, directory, slice, "fine", WaveformSettings{16}));
    fails_with(ErrorCode::invalid_argument, [&] {
        static_cast<void>(record_case_analysis(document, directory, slice, "invalid", WaveformSettings{0}));
    });
    save_case(directory / "case.json", document);
}

void reopen_waveform(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    check(document.analyses.size() == 2 && document.excerpts.size() == 1, "Restore both waveforms and the verified excerpt");
    const auto& saved = document.analyses.front();
    const auto& stored = std::get<std::vector<WaveformPoint>>(saved.measurements);
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 12") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip waveform measurements in schema v12");
    const auto html = render_html_report(document);
    check(html.find("waveform revision") != std::string::npos && html.find("max_points") != std::string::npos &&
        html.find("begin_frame") != std::string::npos && html.find("end_frame") != std::string::npos &&
        html.find("&quot;min&quot;") != std::string::npos && html.find("&quot;max&quot;") != std::string::npos,
        "Render resolution, source frame ranges and extrema in HTML");
    check(std::get<WaveformSettings>(saved.settings).max_points == waveform_settings.max_points &&
        saved.slice.channel.mode == ChannelMode::single && saved.slice.channel.channel == 0, "Restore the resolution and selected channel");

    const auto source = directory / document.sources.front().path;
    const auto decoded = decode(source);
    const auto selected = select_audio(decoded.audio.view(), {waveform_range, saved.slice.channel});
    constexpr std::array<std::uint64_t, 6> boundaries{2031, 2035, 2039, 2043, 2047, 2050};
    check(stored.size() + 1 == boundaries.size(), "Keep five blocks and the shorter final block");
    for (std::size_t i = 0; i < stored.size(); ++i) {
        const auto& point = stored[i];
        const auto samples = selected.view().interleaved.subspan(
            static_cast<std::size_t>(boundaries[i] - waveform_range.begin), static_cast<std::size_t>(boundaries[i + 1] - boundaries[i]));
        const auto [low, high] = std::ranges::minmax(samples);
        check(point.frames.begin == boundaries[i] && point.frames.end == boundaries[i + 1] &&
            point.min == low && point.max == high, "Restore the exact source range and extrema of each block");
    }
    const auto same_point = [](const WaveformPoint& first, const WaveformPoint& second) {
        return first.frames.begin == second.frames.begin && first.frames.end == second.frames.end &&
            first.min == second.min && first.max == second.max && first.rms == second.rms;
    };
    for (const auto input : {ReplayInput::source, ReplayInput::excerpt}) {
        const auto replay = replay_case_analysis(document, directory, "overview", input);
        check(replay.matches_recorded && replay.executed_with.revision == saved.analyzer.revision &&
            std::ranges::equal(std::get<std::vector<WaveformPoint>>(replay.measurements), stored, same_point),
            "Reproduce every block and measurement after moving the case");
    }
    const auto fine = replay_case_analysis(document, directory, "fine");
    const auto& points = std::get<std::vector<WaveformPoint>>(fine.measurements);
    check(fine.matches_recorded && points.size() == 3, "Limit the overview to one block per frame at high resolution");
    for (std::size_t i = 0; i < points.size(); ++i) {
        check(points[i].frames.begin == fine_waveform_range.begin + i && points[i].frames.end == points[i].frames.begin + 1 &&
            points[i].min == points[i].max, "Reproduce single-frame blocks");
    }

    auto changed = document;
    std::get<WaveformSettings>(changed.analyses.front().settings).max_points = 1;
    const auto coarse = replay_case_analysis(changed, directory, "overview");
    check(!coarse.matches_recorded && std::get<std::vector<WaveformPoint>>(coarse.measurements).size() == 1,
        "Use the recorded resolution during replay");
    changed = document;
    std::get<std::vector<WaveformPoint>>(changed.analyses.front().measurements).front().min -= 0.25f;
    check(!replay_case_analysis(changed, directory, "overview").matches_recorded, "Detect a changed extremum");
    changed = document;
    ++std::get<std::vector<WaveformPoint>>(changed.analyses.front().measurements).front().frames.end;
    fails_with(ErrorCode::format, [&] { static_cast<void>(serialize_case(changed)); });

    const auto source_byte = static_cast<std::streamoff>(44 + waveform_range.begin * 4);
    flip_byte(source, source_byte);
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_analysis(document, directory, "overview")); });
    check(replay_case_analysis(document, directory, "overview", ReplayInput::excerpt).matches_recorded,
        "Replay from the verified excerpt after the original is changed");
    flip_byte(source, source_byte);
    const auto excerpt = directory / document.excerpts.front().relative_path;
    flip_byte(excerpt, 60);
    fails_with(ErrorCode::integrity, [&] {
        static_cast<void>(replay_case_analysis(document, directory, "overview", ReplayInput::excerpt));
    });
    flip_byte(excerpt, 60);
    std::cout << "Reopened a relocated waveform case, reproduced block limits and extrema from both inputs, and rejected modified audio\n";
}

constexpr FrameRange spectral_peaks_range{16, 1040};
constexpr FrameRange silent_peaks_range{5000, 6024};
constexpr SpectralPeaksSettings band_peaks_settings{
    {1024, 256, Window::hann, SpectralScale::amplitude}, FrequencyBand{850, 1100}, 1};
constexpr SpectralPeaksSettings density_peaks_settings{
    {1024, 384, Window::hann, SpectralScale::power_density}, FrequencyBand{450, 1100}, 2};

void record_spectral_peaks(const fs::path& directory) {
    fs::create_directories(directory);
    const fs::path relative{"peaks.wav"};
    write_source(directory / relative);
    auto source = register_source(directory / relative);
    source.path = relative;
    CaseDocument document;
    document.title = "Spectral peaks replay";
    document.sources.push_back(source);
    AnalysisSlice slice{source.sha256, 0, spectral_peaks_range, {ChannelMode::average}};
    document.excerpts.push_back(export_case_excerpt(document, directory, slice, "mix", "excerpt.wav"));
    document.analyses.push_back(record_case_analysis(document, directory, slice, "limited", band_peaks_settings, "mix"));
    document.analyses.push_back(record_case_analysis(document, directory, slice, "density", density_peaks_settings, "mix"));
    slice.frames = silent_peaks_range;
    document.analyses.push_back(record_case_analysis(document, directory, slice, "silence",
        SpectralPeaksSettings{band_peaks_settings.fourier, std::nullopt, 2}));
    save_case(directory / "case.json", document);
}

void reopen_spectral_peaks(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    check(document.analyses.size() == 3 && document.excerpts.size() == 1, "Restore three peak analyses and their shared excerpt");
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 13") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip spectral peak measurements in schema v13");
    const auto html = render_html_report(document);
    check(html.find("spectral_peaks revision") != std::string::npos && html.find("window_size") != std::string::npos &&
        html.find("low_hz") != std::string::npos && html.find("frequency_hz") != std::string::npos &&
        html.find("FS peak") != std::string::npos && html.find("FS^2/Hz") != std::string::npos,
        "Render the FFT settings, analysis band, peak frequencies and level units in HTML");

    const auto check_record = [&](const RecordedAnalysis& saved, const SpectralPeaksSettings& expected) {
        const auto& settings = std::get<SpectralPeaksSettings>(saved.settings);
        const auto& stored = std::get<SpectralPeaksReport>(saved.measurements);
        check(settings.fourier == expected.fourier && settings.band && expected.band && settings.max_peaks == expected.max_peaks &&
            settings.band->low_hz == expected.band->low_hz && settings.band->high_hz == expected.band->high_hz &&
            stored.band.low_hz == expected.band->low_hz && stored.band.high_hz == expected.band->high_hz &&
            stored.bin_width_hz == 7.8125 && stored.scale == expected.fourier.scale,
            "Restore the configured FFT, analysis band, peak limit, bin width and scale");
        check(saved.slice.frames.begin == spectral_peaks_range.begin && saved.slice.frames.end == spectral_peaks_range.end &&
            saved.slice.channel.mode == ChannelMode::average, "Restore the selected source frames and mix channel");
        for (const auto input : {ReplayInput::source, ReplayInput::excerpt}) {
            const auto replay = replay_case_analysis(document, directory, saved.id, input);
            const auto& result = std::get<SpectralPeaksReport>(replay.measurements);
            check(replay.matches_recorded && replay.executed_with.revision == saved.analyzer.revision &&
                std::ranges::equal(result.peaks, stored.peaks, [](const SpectralPeak& first, const SpectralPeak& second) {
                    return first.frequency_hz == second.frequency_hz && first.value == second.value;
                }), "Reproduce every saved frequency and level from the source and relocated excerpt");
        }
    };
    const auto& limited = document.analyses[0];
    const auto& density = document.analyses[1];
    check_record(limited, band_peaks_settings);
    check_record(density, density_peaks_settings);
    const auto& amplitude_peaks = std::get<SpectralPeaksReport>(limited.measurements).peaks;
    const auto& density_peaks = std::get<SpectralPeaksReport>(density.measurements).peaks;
    check(amplitude_peaks.size() == 1 && std::abs(amplitude_peaks[0].frequency_hz - 1000) < 1 &&
        std::abs(amplitude_peaks[0].value - 3000.0 / 65536) < 1e-4,
        "Exclude the louder 500 Hz tone outside the requested band and preserve the 1000 Hz amplitude");
    constexpr double hann_density_factor = 1023.0 / (3 * sample_rate);
    constexpr double left_amplitude = 10000.0 / 65536;
    constexpr double right_amplitude = 3000.0 / 65536;
    check(density_peaks.size() == 2 && std::abs(density_peaks[0].frequency_hz - 500) < 1 &&
        std::abs(density_peaks[1].frequency_hz - 1000) < 1 &&
        std::abs(density_peaks[0].value - left_amplitude * left_amplitude * hann_density_factor) < 1e-6 &&
        std::abs(density_peaks[1].value - right_amplitude * right_amplitude * hann_density_factor) < 1e-6,
        "Keep the two strongest tones in descending order with their expected power densities");
    const auto& silence = std::get<SpectralPeaksReport>(document.analyses[2].measurements);
    check(!std::get<SpectralPeaksSettings>(document.analyses[2].settings).band && silence.band.low_hz == 0 &&
        silence.band.high_hz == sample_rate / 2.0 && silence.peaks.empty() &&
        replay_case_analysis(document, directory, "silence").matches_recorded,
        "Restore the default Nyquist band and replay an empty peak list in silence");

    auto changed = document;
    std::get<SpectralPeaksSettings>(changed.analyses.front().settings).band = FrequencyBand{400, 600};
    const auto replay = replay_case_analysis(changed, directory, "limited");
    const auto& moved_peaks = std::get<SpectralPeaksReport>(replay.measurements).peaks;
    check(!replay.matches_recorded && moved_peaks.size() == 1 && std::abs(moved_peaks[0].frequency_hz - 500) < 1,
        "Apply the saved band when replaying the peak detector");
    changed = document;
    auto& changed_peak = std::get<SpectralPeaksReport>(changed.analyses.front().measurements).peaks.front();
    changed_peak.value *= 2;
    check(!replay_case_analysis(changed, directory, "limited").matches_recorded, "Detect an altered peak level");
    changed_peak.frequency_hz = 500;
    fails_with(ErrorCode::format, [&] { static_cast<void>(serialize_case(changed)); });

    const auto source = directory / document.sources.front().path;
    const auto source_byte = static_cast<std::streamoff>(44 + spectral_peaks_range.begin * 4 + 2);
    flip_byte(source, source_byte);
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_analysis(document, directory, "limited")); });
    check(replay_case_analysis(document, directory, "limited", ReplayInput::excerpt).matches_recorded,
        "Replay from the verified excerpt after the original is changed");
    flip_byte(source, source_byte);
    std::cout << "Reopened a relocated spectral peaks case and reproduced known frequencies and levels from both inputs\n";
}

constexpr FrameRange filtered_excerpt_range{129, 1665};
constexpr FrequencyBand filtered_excerpt_band{850, 1600};

void record_filtered_excerpt(const fs::path& directory) {
    fs::create_directories(directory);
    const fs::path relative{"two-tones.wav"};
    const fs::path filtered_path = fs::path("clips") / u8"filtr\u00e9 850-1600 #1.wav";
    write_source(directory / relative);
    auto source = register_source(directory / relative);
    source.path = relative;
    CaseDocument document;
    document.title = "Filtered listening replay";
    document.sources.push_back(source);
    const AnalysisSlice slice{source.sha256, 0, filtered_excerpt_range, {ChannelMode::average}};
    document.excerpts.push_back(export_case_excerpt(document, directory, slice, "mix", "mix.wav"));
    document.filtered_excerpts.push_back(record_case_filtered_excerpt(document, directory, slice, "filtered",
        filtered_excerpt_band, filtered_path, "mix"));
    const auto& record = document.filtered_excerpts.front();
    check(record.sha256 != document.excerpts.front().sha256 && verify_case_filtered_excerpt(directory, record),
        "Export and hash the filtered WAV independently of the raw excerpt");

    fails_with(ErrorCode::invalid_argument, [&] {
        static_cast<void>(record_case_filtered_excerpt(document, directory, slice, "wrong-band", {850, 4001}, "invalid.wav"));
    });
    check(!fs::exists(directory / "invalid.wav"), "A band outside Nyquist must leave no output");
    fails_with(ErrorCode::integrity, [&] {
        static_cast<void>(record_case_filtered_excerpt(document, directory, slice, "another", {0, 2000}, filtered_path));
    });
    check(verify_case_filtered_excerpt(directory, record), "Refuse to overwrite a saved filtered WAV");
    save_case(directory / "case.json", document);
    std::ofstream(directory / "report.html", std::ios::binary) << render_html_report(document);
}

void reopen_filtered_excerpt(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    check(document.filtered_excerpts.size() == 1 && document.excerpts.size() == 1, "Restore the filtered WAV and raw input excerpt");
    const auto& record = document.filtered_excerpts.front();
    const auto path = directory / record.relative_path;
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 14") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip the filtered WAV recipe in schema v14");
    check(record.slice.frames.begin == filtered_excerpt_range.begin && record.slice.frames.end == filtered_excerpt_range.end &&
        record.slice.channel.mode == ChannelMode::average && record.excerpt_id == "mix" && record.sample_rate == sample_rate &&
        record.band.low_hz == filtered_excerpt_band.low_hz && record.band.high_hz == filtered_excerpt_band.high_hz,
        "Restore the exact frame selection, channel mix and frequency band");
    check(verify_case_filtered_excerpt(directory, record) && record.sha256 == sha256(path),
        "The stored SHA-256 covers every byte of the relocated WAV");
    const auto html = render_html_report(document);
    check(html.find("Filtered listening") != std::string::npos && html.find("850.0 &ndash; 1600.0 Hz") != std::string::npos &&
        html.find("frames [129, 1665)") != std::string::npos && html.find(record.sha256) != std::string::npos &&
        html.find("<audio controls") != std::string::npos && html.find("./clips/filtr%C3%A9%20850-1600%20%231.wav") != std::string::npos,
        "Render the band, frame range, WAV digest and portable playback URL");

    const auto saved = decode(path);
    const auto raw = decode(directory / document.excerpts.front().relative_path);
    const auto frames = filtered_excerpt_range.end - filtered_excerpt_range.begin;
    check(saved.result.track.codec == "pcm_f32le" && saved.audio.channels == 1 && saved.audio.sample_rate == sample_rate &&
        saved.audio.view().frame_count() == frames, "Archive the filtered output as a mono float32 WAV with the selected frame count");
    const FourierOptions fft{1024, 1024, Window::hann, SpectralScale::amplitude};
    const Selection steady{FrameRange{512, frames}, {}};
    const auto before = spectrum(raw.audio.view(), fft, steady);
    const auto after = spectrum(saved.audio.view(), fft, steady);
    check(after.bins[64] < 0.4 * before.bins[64] && after.bins[128] > 0.65 * before.bins[128],
        "Attenuate the out-of-band 500 Hz tone while preserving most of the in-band 1 kHz tone");

    for (const auto input : {ReplayInput::source, ReplayInput::excerpt}) {
        const auto result = replay_case_filtered_excerpt(document, directory, "filtered", input);
        check(result.matches_recorded && result.sha256 == record.sha256 && result.audio.sample_rate == sample_rate &&
            result.audio.channels == 1 && result.audio.interleaved == saved.audio.interleaved &&
            result.executed_with.revision == record.analyzer.revision,
            "Refilter the verified PCM and reproduce the WAV hash and samples from either input");
    }
    auto changed = document;
    changed.filtered_excerpts.front().band = {0, 550};
    check(!replay_case_filtered_excerpt(changed, directory, "filtered").matches_recorded, "A different saved band changes the replay digest");
    changed.filtered_excerpts.front().relative_path = document.excerpts.front().relative_path;
    fails_with(ErrorCode::format, [&] { static_cast<void>(serialize_case(changed)); });
    changed = document;
    ++changed.filtered_excerpts.front().analyzer.revision;
    fails_with(ErrorCode::unsupported, [&] { static_cast<void>(replay_case_filtered_excerpt(changed, directory, "filtered")); });

    flip_byte(path, 60);
    check(!verify_case_filtered_excerpt(directory, record), "Reject modified archived filtered media");
    check(replay_case_filtered_excerpt(document, directory, "filtered").matches_recorded && !verify_case_filtered_excerpt(directory, record),
        "Recompute the saved digest independently without modifying the archived WAV");
    flip_byte(path, 60);
    const auto source = directory / document.sources.front().path;
    const auto source_byte = static_cast<std::streamoff>(44 + filtered_excerpt_range.begin * 4);
    flip_byte(source, source_byte);
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_filtered_excerpt(document, directory, "filtered")); });
    check(replay_case_filtered_excerpt(document, directory, "filtered", ReplayInput::excerpt).matches_recorded,
        "The verified raw excerpt remains usable after alteration of the original");
    flip_byte(source, source_byte);
    std::cout << "Reopened a relocated filtered listening case and reproduced the exact WAV SHA-256 and samples\n";
}

constexpr FrameRange channel_stats_range{1001, 6005};
constexpr StatsSettings channel_stats_settings{0.75};

void record_channel_stats(const fs::path& directory) {
    fs::create_directories(directory);
    const fs::path relative{"levels.wav"};
    write_stereo_pcm16(directory / relative, total_frames, [](std::uint32_t frame) {
        constexpr std::array left{8192, -16384, 24576, -8192};
        constexpr std::array right{-32768, 0, 8192, -16384};
        if (frame < channel_stats_range.begin || frame >= channel_stats_range.end) return std::array{-32768, 32767};
        return std::array{left[frame % left.size()], right[frame % right.size()]};
    });
    auto source = register_source(directory / relative);
    source.path = relative;
    CaseDocument document;
    document.title = "Per-channel statistics replay";
    document.sources.push_back(source);
    document.channel_stats.push_back(record_case_channel_stats(document, directory, source.sha256, 0, channel_stats_range,
        "levels", channel_stats_settings));
    document.channel_stats.push_back(record_case_channel_stats(document, directory, source.sha256, 0,
        {channel_stats_range.begin, channel_stats_range.begin + 1}, "first-frame"));
    fails_with(ErrorCode::invalid_argument, [&] {
        static_cast<void>(record_case_channel_stats(document, directory, source.sha256, 0, channel_stats_range, "threshold", {0}));
    });
    fails_with(ErrorCode::invalid_argument, [&] {
        static_cast<void>(record_case_channel_stats(document, directory, source.sha256, 0, {total_frames - 1, total_frames + 1}, "past-end"));
    });
    save_case(directory / "case.json", document);
}

void reopen_channel_stats(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    check(document.channel_stats.size() == 2, "Restore both channel statistics records");
    const auto& record = document.channel_stats.front();
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 15") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip all per-channel measurements in schema v15");
    check(record.frames.begin == channel_stats_range.begin && record.frames.end == channel_stats_range.end &&
        record.settings.full_scale_threshold == channel_stats_settings.full_scale_threshold && record.stream_index == 0 &&
        record.source_sha256 == document.sources.front().sha256, "Restore the source, stream, frame selection and clipping threshold");
    const auto html = render_html_report(document);
    check(html.find("Per-channel signal statistics") != std::string::npos && html.find("Channel index") != std::string::npos &&
        html.find("Peak (FS)") != std::string::npos && html.find("RMS (FS)") != std::string::npos &&
        html.find("DC offset (FS)") != std::string::npos && html.find("Samples at or above threshold") != std::string::npos &&
        html.find("frames [1001, 6005)") != std::string::npos && html.find("Clipping threshold 0.75 FS") != std::string::npos &&
        html.find("<td>1251</td>") != std::string::npos, "Render each channel and clipping count with the saved range and threshold");

    constexpr auto frames = channel_stats_range.end - channel_stats_range.begin;
    const std::array expected{SignalStats{frames, 0.75, std::sqrt(0.234375), 0.0625, frames / 4},
        SignalStats{frames, 1.0, std::sqrt(0.328125), -0.3125, frames / 4}};
    const auto same_stats = [](const SignalStats& a, const SignalStats& b) {
        return a.frames == b.frames && a.peak == b.peak && a.rms == b.rms &&
            a.dc_offset == b.dc_offset && a.full_scale_samples == b.full_scale_samples;
    };
    check(std::ranges::equal(record.channels, expected, same_stats),
        "Restore the known peak, RMS, signed DC offset and inclusive threshold count in decoded channel order");
    const auto replay = replay_case_channel_stats(document, directory, "levels");
    check(replay.matches_recorded && replay.executed_with.revision == record.analyzer.revision &&
        std::ranges::equal(replay.channels, expected, same_stats), "Reproduce both channel measurements after relocating the case");
    const std::array first_frame{SignalStats{1, 0.5, 0.5, -0.5, 0}, SignalStats{1, 0, 0, 0, 0}};
    const auto single = replay_case_channel_stats(document, directory, "first-frame");
    check(single.matches_recorded && std::ranges::equal(single.channels, first_frame, same_stats),
        "Replay a single frame at the selected source position");

    auto changed = document;
    changed.channel_stats.front().settings.full_scale_threshold = 0.875;
    const auto higher_threshold = replay_case_channel_stats(changed, directory, "levels");
    check(!higher_threshold.matches_recorded && higher_threshold.channels[0].full_scale_samples == 0 &&
        higher_threshold.channels[1].full_scale_samples == frames / 4, "Apply the recorded threshold independently to every channel");
    changed = document;
    changed.channel_stats.front().channels.front().dc_offset = 0;
    check(!replay_case_channel_stats(changed, directory, "levels").matches_recorded, "Detect a changed channel measurement");
    --changed.channel_stats.front().channels.front().frames;
    fails_with(ErrorCode::format, [&] { static_cast<void>(serialize_case(changed)); });

    const auto source = directory / document.sources.front().path;
    const auto offset = static_cast<std::streamoff>(44 + channel_stats_range.begin * 4);
    flip_byte(source, offset);
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_channel_stats(document, directory, "levels")); });
    flip_byte(source, offset);
    std::cout << "Reopened a relocated case, reproduced statistics independently for both channels, and rejected modified PCM\n";
}

constexpr FrameRange channel_excerpt_range{511, 2590};

void record_channel_excerpts(const fs::path& directory) {
    fs::create_directories(directory);
    const fs::path relative{"stereo.wav"};
    write_stereo_pcm16(directory / relative, total_frames, [](std::uint32_t frame) {
        constexpr std::array<std::array<int, 2>, 4> samples{{{16384, -8192}, {-24576, 24576}, {0, 8192}, {8192, 8192}}};
        return samples[frame % samples.size()];
    });
    auto source = register_source(directory / relative);
    source.path = relative;
    CaseDocument document;
    document.title = "Channel mix and difference replay";
    document.sources.push_back(source);
    const AnalysisSlice mix{source.sha256, 0, channel_excerpt_range, {ChannelMode::average}};
    const AnalysisSlice difference{source.sha256, 0, channel_excerpt_range, {ChannelMode::difference, 1, 0}};
    document.excerpts.push_back(export_case_excerpt(document, directory, mix, "mix", fs::path("clips") / "mix.wav"));
    document.excerpts.push_back(export_case_excerpt(document, directory, difference, "difference", fs::path("clips") / "difference.wav"));
    check(document.excerpts[0].sha256 != document.excerpts[1].sha256, "The mix and difference must produce different WAV digests");
    save_case(directory / "case.json", document);
}

void reopen_channel_excerpts(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    check(document.excerpts.size() == 2, "Restore the channel mix and difference WAVs");
    const auto& mix = document.excerpts[0];
    const auto& difference = document.excerpts[1];
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 2") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip versioned excerpt recipes in the existing manifest schema");
    check(mix.slice.channel.mode == ChannelMode::average && difference.slice.channel.mode == ChannelMode::difference &&
        difference.slice.channel.channel == 1 && difference.slice.channel.other_channel == 0,
        "Restore both channel modes and the ordered pair used for subtraction");
    const auto html = render_html_report(document);
    check(html.find("Average of all decoded channels (0&ndash;1)") != std::string::npos &&
        html.find("Difference (channel 1 minus channel 0)") != std::string::npos &&
        html.find("frames [511, 2590)") != std::string::npos && html.find(mix.sha256) != std::string::npos &&
        html.find(difference.sha256) != std::string::npos && html.find("WAV export revision 1") != std::string::npos,
        "Display both modes, channel operands, source frame range, exporter revision and WAV digests in HTML");

    const auto check_excerpt = [&](const CaseExcerpt& clip, const std::array<float, 4>& expected) {
        const auto path = directory / clip.relative_path;
        check(clip.slice.frames.begin == channel_excerpt_range.begin && clip.slice.frames.end == channel_excerpt_range.end &&
            clip.slice.stream_index == 0 && clip.slice.source_sha256 == document.sources.front().sha256 && clip.derivation &&
            clip.derivation->source_channels == 2 && !clip.derivation->analyzer.library_version.empty() &&
            clip.derivation->analyzer.decoder_version == ffmpeg_version(),
            "Restore exact source coordinates, decoded channel count and exporter versions");
        check(verify_case_excerpt(directory, clip) && sha256(path) == clip.sha256, "The recorded SHA-256 covers the relocated WAV");
        const auto wav = decode(path);
        const auto replay = replay_case_excerpt(document, directory, clip.id);
        check(replay.matches_recorded && replay.sha256 == clip.sha256 && replay.executed_with.revision == clip.derivation->analyzer.revision &&
            wav.result.track.codec == "pcm_f32le" && wav.audio.channels == 1 && replay.audio.channels == 1 &&
            replay.audio.sample_rate == sample_rate && replay.audio.interleaved == wav.audio.interleaved &&
            replay.audio.view().frame_count() == channel_excerpt_range.end - channel_excerpt_range.begin,
            "Regenerate the mono float32 WAV digest and samples after reopening the relocated case");
        for (std::size_t i = 0; i < replay.audio.interleaved.size(); ++i) {
            check(replay.audio.interleaved[i] == expected[(channel_excerpt_range.begin + i) % expected.size()],
                "Apply the selected channel operation to the exact source frames without clipping");
        }
    };
    check_excerpt(mix, {0.125f, 0.0f, 0.125f, 0.25f});
    check_excerpt(difference, {-0.75f, 1.5f, 0.25f, 0.0f});

    auto changed = document;
    auto& channel = changed.excerpts[1].slice.channel;
    std::swap(channel.channel, channel.other_channel);
    const auto swapped = replay_case_excerpt(changed, directory, "difference");
    check(!swapped.matches_recorded && swapped.audio.interleaved[2] == -1.5f, "Replay the saved subtraction order and report a changed WAV");
    changed = document;
    ++changed.excerpts[0].derivation->analyzer.revision;
    fails_with(ErrorCode::unsupported, [&] { static_cast<void>(replay_case_excerpt(changed, directory, "mix")); });
    changed.excerpts[0].derivation.reset();
    const auto legacy = parse_case(serialize_case(changed));
    check(!legacy.excerpts[0].derivation && replay_case_excerpt(legacy, directory, "mix").matches_recorded,
        "Replay legacy excerpts whose manifest lacks derivation metadata");

    const auto mixed_wav = directory / mix.relative_path;
    flip_byte(mixed_wav, 60);
    check(!verify_case_excerpt(directory, mix) && replay_case_excerpt(document, directory, "mix").matches_recorded &&
        !verify_case_excerpt(directory, mix), "Reproduce the digest independently of a tampered archive without rewriting it");
    flip_byte(mixed_wav, 60);
    const auto original = directory / document.sources.front().path;
    flip_byte(original, 44 + static_cast<std::streamoff>(channel_excerpt_range.begin * 4));
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_excerpt(document, directory, "difference")); });
    flip_byte(original, 44 + static_cast<std::streamoff>(channel_excerpt_range.begin * 4));
    std::cout << "Reopened the relocated channel excerpts and reproduced the exact WAV digests for the mix and difference\n";
}

constexpr FrameRange welch_range{1913, 2576};
constexpr FourierOptions welch_fft{256, 128, Window::rectangular, SpectralScale::power_density};

void record_welch(const fs::path& directory) {
    fs::create_directories(directory);
    const fs::path relative{"welch.wav"};
    write_stereo_pcm16(directory / relative, total_frames, [](std::uint32_t frame) {
        if (frame < welch_range.begin || frame >= welch_range.end) return std::array{-16384, 16384};
        const auto offset = frame - welch_range.begin;
        if (offset >= 640) return std::array{-16384, 32767}; // Incomplete tail after the last Welch window.
        constexpr std::array amplitudes{8192, 24576, 0};
        constexpr std::array tone{0, 1, 0, -1}; // 2 kHz at 8 kHz sampling.
        return std::array{-16384, amplitudes[offset / welch_fft.window_size] * tone[offset % tone.size()]};
    });
    auto source = register_source(directory / relative);
    source.path = relative;
    CaseDocument document;
    document.title = "Welch power spectral density replay";
    document.sources.push_back(source);
    const AnalysisSlice slice{source.sha256, 0, welch_range, {ChannelMode::single, 1}};
    document.excerpts.push_back(export_case_excerpt(document, directory, slice, "right", "excerpt.wav"));
    document.analyses.push_back(record_case_analysis(document, directory, slice, "welch", welch_fft, "right"));
    save_case(directory / "case.json", document);
}

void reopen_welch(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    check(document.analyses.size() == 1 && document.excerpts.size() == 1, "Restore the Welch PSD and its verified input excerpt");
    const auto& record = document.analyses.front();
    const auto& stored = std::get<Spectrum>(record.measurements);
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 2") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip the complete Welch PSD in the spectrum manifest format");
    check(record.slice.frames.begin == welch_range.begin && record.slice.frames.end == welch_range.end &&
        record.slice.channel.mode == ChannelMode::single && record.slice.channel.channel == 1 &&
        std::get<FourierOptions>(record.settings) == welch_fft && stored.scale == SpectralScale::power_density,
        "Restore the source frames, selected channel, FFT size, hop, window and density scale");
    check(stored.bin_width_hz == 31.25 && stored.bins.size() == 129,
        "Restore the 31.25 Hz spacing and every bin from DC to Nyquist");
    const auto html = render_html_report(document);
    check(html.find("Welch power spectral density</summary>") != std::string::npos && html.find("Frequency spacing 31.25 Hz") != std::string::npos &&
        html.find("FS<sup>2</sup>/Hz") != std::string::npos && html.find("hop_size") != std::string::npos &&
        html.find("&quot;bins&quot;: [") != std::string::npos, "Render the FFT recipe, resolution, units and density values in HTML");

    constexpr auto tone_bin = 64;
    const auto integrated = std::accumulate(stored.bins.begin(), stored.bins.end(), 0.0) * stored.bin_width_hz;
    // The four windows contain low, low/high, high, and high/silent portions.
    check(std::ranges::max_element(stored.bins) == stored.bins.begin() + tone_bin &&
        std::abs(stored.bins[tone_bin] - 0.0040625) < 1e-12 && std::abs(integrated - 0.15234375) < 1e-12,
        "Locate 2 kHz and verify the expected Welch average and integrated power over four windows");
    for (const auto input : {ReplayInput::source, ReplayInput::excerpt}) {
        const auto replay = replay_case_analysis(document, directory, "welch", input);
        const auto& result = std::get<Spectrum>(replay.measurements);
        check(replay.matches_recorded && replay.executed_with.revision == record.analyzer.revision &&
            result.scale == stored.scale && result.bin_width_hz == stored.bin_width_hz && result.bins == stored.bins,
            "Reproduce the entire frequency grid and every density from either verified input");
    }

    auto changed = document;
    std::get<FourierOptions>(changed.analyses.front().settings).hop_size = 256;
    const auto no_overlap = replay_case_analysis(changed, directory, "welch");
    check(!no_overlap.matches_recorded && std::abs(std::get<Spectrum>(no_overlap.measurements).bins[tone_bin] - 0.005) < 1e-12,
        "Apply the recorded FFT hop during replay");
    changed = document;
    auto& altered = std::get<Spectrum>(changed.analyses.front().measurements);
    altered.bins[tone_bin] *= 2;
    check(!replay_case_analysis(changed, directory, "welch").matches_recorded, "Detect a changed density value");
    altered.bins.pop_back();
    fails_with(ErrorCode::format, [&] { static_cast<void>(serialize_case(changed)); });

    const auto source = directory / document.sources.front().path;
    const auto offset = static_cast<std::streamoff>(44 + welch_range.begin * 4 + 2);
    flip_byte(source, offset);
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_analysis(document, directory, "welch")); });
    check(replay_case_analysis(document, directory, "welch", ReplayInput::excerpt).matches_recorded,
        "Replay the Welch PSD from the verified excerpt independently of the altered original");
    flip_byte(source, offset);
    std::cout << "Reopened a relocated Welch case and reproduced every band and the frequency spacing from both inputs\n";
}

constexpr std::uint64_t anomaly_block = 256;
constexpr FrameRange anomaly_range{1539, 1539 + 10 * anomaly_block};
constexpr std::uint64_t clipped_frames = 12;
constexpr ScanOptions anomaly_options{
    .silence_dbfs = -60,
    .minimum_silence_seconds = 0.08,
    .full_scale_threshold = 0.875,
    .minimum_full_scale_frames = 10,
    .level_jump_db = 30,
    .spectral_change_db = 18,
    .tone_prominence_db = 27,
    .minimum_tone_seconds = 0.072,
    .scan_window_seconds = 0.032,
    .minimum_tone_hz = 320,
};

void record_anomalies(const fs::path& directory) {
    fs::create_directories(directory);
    const fs::path relative{"anomalies.wav"};
    write_stereo_pcm16(directory / relative, total_frames, [](std::uint32_t frame) {
        if (frame < anomaly_range.begin || frame >= anomaly_range.end) return std::array{0, 16384};
        const auto offset = frame - anomaly_range.begin;
        int sample = 0;
        if (offset < 3 * anomaly_block) {
            const auto phase = 2 * std::numbers::pi * static_cast<double>(offset % 16) / 16;
            sample = static_cast<int>(std::lround(8192 * std::sin(phase))); // 500 Hz.
        } else if (offset < 6 * anomaly_block) {
            constexpr std::array tone{0, 8192, 0, -8192}; // 2 kHz.
            sample = tone[offset % tone.size()];
        } else if (frame >= anomaly_range.end - clipped_frames) {
            sample = -32768;
        }
        return std::array{0, sample};
    });
    auto source = register_source(directory / relative);
    source.path = relative;
    CaseDocument document;
    document.title = "Signal anomalies replay";
    document.sources.push_back(source);
    AnalysisSlice slice{source.sha256, 0, anomaly_range, {ChannelMode::single, 1}};
    document.excerpts.push_back(export_case_excerpt(document, directory, slice, "right", "excerpt.wav"));
    document.analyses.push_back(record_case_analysis(document, directory, slice, "anomalies", anomaly_options, "right"));
    slice.frames.end = slice.frames.begin + 1;
    document.analyses.push_back(record_case_analysis(document, directory, slice, "one-frame", anomaly_options));
    save_case(directory / "case.json", document);
}

void reopen_anomalies(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    check(document.analyses.size() == 2 && document.excerpts.size() == 1, "Restore both scans and their verified input excerpt");
    const auto& record = document.analyses.front();
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 2") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip anomaly measurements in the existing case schema");
    const auto& saved = std::get<ScanOptions>(record.settings);
    check(saved.silence_dbfs == anomaly_options.silence_dbfs && saved.minimum_silence_seconds == anomaly_options.minimum_silence_seconds &&
        saved.full_scale_threshold == anomaly_options.full_scale_threshold && saved.minimum_full_scale_frames == anomaly_options.minimum_full_scale_frames &&
        saved.level_jump_db == anomaly_options.level_jump_db && saved.spectral_change_db == anomaly_options.spectral_change_db &&
        saved.tone_prominence_db == anomaly_options.tone_prominence_db && saved.minimum_tone_seconds == anomaly_options.minimum_tone_seconds &&
        saved.scan_window_seconds == anomaly_options.scan_window_seconds && saved.minimum_tone_hz == anomaly_options.minimum_tone_hz,
        "Restore every scan threshold and window parameter");
    check(record.slice.frames.begin == anomaly_range.begin && record.slice.frames.end == anomaly_range.end &&
        record.slice.channel.mode == ChannelMode::single && record.slice.channel.channel == 1, "Restore the source frame range and selected channel");
    const auto html = render_html_report(document);
    check(html.find("Channel and scan thresholds") != std::string::npos && html.find("&quot;full_scale_threshold&quot;: 0.875") != std::string::npos &&
        html.find("[4087, 4099)") != std::string::npos && html.find("1.0 FS peak") != std::string::npos &&
        html.find("Level jump</th>") != std::string::npos && html.find("Silence</th>") != std::string::npos &&
        html.find("Full scale</th>") != std::string::npos && html.find("Spectral change</th>") != std::string::npos &&
        html.find("Persistent tone</th>") != std::string::npos && html.find("Frequency band (Hz)") != std::string::npos &&
        html.find("No anomalies detected with these thresholds.") != std::string::npos,
        "Render scan thresholds, named findings, source ranges, measurements with units and the empty result");

    const auto& stored = std::get<std::vector<Finding>>(record.measurements);
    const auto same_band = [](const std::optional<FrequencyBand>& first, const std::optional<FrequencyBand>& second) {
        return first.has_value() == second.has_value() &&
            (!first || (first->low_hz == second->low_hz && first->high_hz == second->high_hz));
    };
    const auto find_expected = [&](FindingKind kind, FrameRange range, std::optional<FrequencyBand> band = {}) -> const Finding& {
        const auto found = std::ranges::find_if(stored, [&](const Finding& item) {
            return item.kind == kind && item.frames.begin == range.begin && item.frames.end == range.end && same_band(item.band, band);
        });
        check(found != stored.end(), "Restore expected finding type, source frames and optional frequency band");
        return *found;
    };
    const auto transition = anomaly_range.begin + 3 * anomaly_block;
    const auto silence = anomaly_range.begin + 6 * anomaly_block;
    check(find_expected(FindingKind::silence, {silence, silence + 3 * anomaly_block}).measurement == -160,
        "Restore the RMS level of the silence");
    check(find_expected(FindingKind::full_scale, {anomaly_range.end - clipped_frames, anomaly_range.end}).measurement == 1.0,
        "Restore the peak of the clipped samples");
    const auto level_jump = find_expected(FindingKind::level_jump, {silence, silence + anomaly_block}).measurement;
    check(std::abs(level_jump - (-160.0 - 10 * std::log10(0.03125))) < 1e-10, "Restore the signed level change into silence");
    check(find_expected(FindingKind::spectral_change, {transition, transition + anomaly_block}, FrequencyBand{250, 1000}).measurement
        <= -anomaly_options.spectral_change_db, "Restore the spectral energy loss in the first tone's band");
    check(find_expected(FindingKind::persistent_tone, {transition, silence}, FrequencyBand{1968.75, 2031.25}).measurement
        >= anomaly_options.tone_prominence_db, "Restore the prominence and band of the persistent 2 kHz tone");

    for (const auto input : {ReplayInput::source, ReplayInput::excerpt}) {
        const auto replay = replay_case_analysis(document, directory, "anomalies", input);
        const auto& findings = std::get<std::vector<Finding>>(replay.measurements);
        check(replay.matches_recorded && replay.executed_with.revision == record.analyzer.revision &&
            std::ranges::equal(stored, findings, [&](const Finding& first, const Finding& second) {
                return first.kind == second.kind && first.frames.begin == second.frames.begin && first.frames.end == second.frames.end &&
                    first.measurement == second.measurement && same_band(first.band, second.band);
            }), "Reproduce each recorded anomaly from either verified input after reopening");
    }
    const auto empty = replay_case_analysis(document, directory, "one-frame");
    check(empty.matches_recorded && std::get<std::vector<Finding>>(empty.measurements).empty(), "Replay a scan with no findings");

    auto changed = document;
    std::get<ScanOptions>(changed.analyses.front().settings).minimum_full_scale_frames = clipped_frames + 1;
    const auto strict = replay_case_analysis(changed, directory, "anomalies");
    check(!strict.matches_recorded && std::ranges::none_of(std::get<std::vector<Finding>>(strict.measurements), [](const Finding& item) {
        return item.kind == FindingKind::full_scale;
    }), "Use the saved clipping duration when replaying");
    changed = document;
    auto& altered = std::get<std::vector<Finding>>(changed.analyses.front().measurements).front();
    altered.measurement += 1;
    check(!replay_case_analysis(changed, directory, "anomalies").matches_recorded, "Report a changed anomaly measurement");
    altered.frames.end = anomaly_range.end + 1;
    fails_with(ErrorCode::format, [&] { static_cast<void>(serialize_case(changed)); });

    const auto source = directory / document.sources.front().path;
    const auto offset = static_cast<std::streamoff>(44 + anomaly_range.begin * 4 + 2);
    flip_byte(source, offset);
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_analysis(document, directory, "anomalies")); });
    check(replay_case_analysis(document, directory, "anomalies", ReplayInput::excerpt).matches_recorded,
        "Replay with the verified excerpt after the original was altered");
    flip_byte(source, offset);
    std::cout << "Reopened a relocated case and reproduced every anomaly, range, band and measurement from both inputs\n";
}

std::array<Annotation, 3> manual_annotations(const std::string& digest) {
    return {{
        {"band", digest, 0, {1543, 2639}, FrequencyBand{437.123456789, 1937.987654321}, {ChannelMode::difference, 1, 0},
            "R\xC3\xA9" "sonance <A & B>", "Premi\xC3\xA8" "re ligne <voix> & \"souffle\"\r\nSeconde ligne",
            FourierOptions{1024, 256, Window::hamming, SpectralScale::power_density}},
        {"point", digest, 0, {2211, 2211}, {}, {ChannelMode::single, 1}, "Click", "", {}},
        {"mix", digest, 0, {3000, 3029}, FrequencyBand{0, 4000}, {ChannelMode::average}, "Mix", "Whole frequency range", {}},
    }};
}

void record_annotations(const fs::path& directory) {
    fs::create_directories(directory / "media");
    const auto relative = fs::path("media") / u8"prise-\u00e9coute.wav";
    write_source(directory / relative);
    auto source = register_source(directory / relative);
    source.path = relative;
    CaseDocument document;
    document.title = "Manual annotation restoration";
    document.sources.push_back(source);
    const auto annotations = manual_annotations(source.sha256);
    document.annotations.assign(annotations.begin(), annotations.end());
    save_case(directory / "case.json", document);
}

void reopen_annotations(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    check(document.sources.size() == 1 && document.annotations.size() == 3, "Restore all annotations and their source");
    auto source = document.sources.front();
    check(source.path == fs::path("media") / u8"prise-\u00e9coute.wav", "Restore the source path relative to the case");
    source.path = directory / source.path;
    check(verify_source(source), "Resolve and verify the original in the relocated case");
    const auto expected = manual_annotations(source.sha256);
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto& saved = document.annotations[i];
        const auto& original = expected[i];
        check(saved.id == original.id && saved.source_sha256 == original.source_sha256 && saved.stream_index == original.stream_index &&
            saved.frames.begin == original.frames.begin && saved.frames.end == original.frames.end,
            "Restore each annotation's identity, source and exact frame coordinates");
        check(saved.channel.mode == original.channel.mode && saved.channel.channel == original.channel.channel &&
            saved.channel.other_channel == original.channel.other_channel, "Restore the channel mode and ordered channel selection");
        check(saved.band.has_value() == original.band.has_value() &&
            (!saved.band || (saved.band->low_hz == original.band->low_hz && saved.band->high_hz == original.band->high_hz)) &&
            saved.fourier == original.fourier, "Restore optional frequency bands and FFT settings exactly");
        check(saved.label == original.label && saved.note == original.note, "Restore UTF-8 labels and multiline notes byte for byte");
    }
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 1") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip manual annotations in the existing manifest format");

    const auto html = render_html_report(document);
    check(html.find("R\xC3\xA9" "sonance &lt;A &amp; B&gt;") != std::string::npos &&
        html.find("&lt;voix&gt; &amp; &quot;souffle&quot;\r\nSeconde ligne") != std::string::npos,
        "Display the restored UTF-8 label and notes as escaped multiline text");
    check(html.find("Difference (channel 1 minus channel 0) &middot; frames [1543, 2639)") != std::string::npos &&
        html.find("Single channel 1 &middot; frame 2211") != std::string::npos &&
        html.find("Average of all decoded channels &middot; frames [3000, 3029)") != std::string::npos &&
        html.find("437.123456789 &ndash; 1937.987654321 Hz") != std::string::npos,
        "Display all channel modes, exact frame locations and precise frequency boundaries");
    std::cout << "Reopened the relocated case and restored manual interval and point annotations with their text, channels and bands\n";
}

std::array<AnalysisLogEntry, 3> processing_history(const std::string& original, const std::string& comparison) {
    return {{
        {"2026-11-22T14:33:12.123456Z", original, "Spectrum <FFT> & review",
            {{"fft_size", "1024"}, {"window<type>", "Hann & 50% overlap"}, {"empty_value", ""},
                {"note", "V\xC3\xA9rifi\xC3\xA9\r\n  second line"}}},
        {"2026-11-22T14:33:12.123456Z", comparison, "Verify comparison recording", {}},
        {"2026-11-22T14:00:00Z", {}, "Save case", {{"format", "JSON"}}},
    }};
}

void record_history(const fs::path& directory) {
    fs::create_directories(directory);
    const fs::path original{"original.wav"};
    const fs::path comparison{"comparison.wav"};
    write_source(directory / original);
    write_stereo_pcm16(directory / comparison, 64, [](std::uint32_t) { return std::array{8192, -16384}; });
    CaseDocument document;
    document.title = "Processing history restoration";
    for (const auto& relative : {original, comparison}) {
        auto source = register_source(directory / relative);
        source.path = relative;
        document.sources.push_back(std::move(source));
    }
    const auto log = processing_history(document.sources[0].sha256, document.sources[1].sha256);
    document.history.assign(log.begin(), log.end());
    save_case(directory / "case.json", document);
}

void reopen_history(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    check(document.sources.size() == 2 && document.history.size() == 3, "Restore both source references and every history entry");
    const auto original_hash = sha256(directory / "original.wav");
    const auto comparison_hash = sha256(directory / "comparison.wav");
    check(original_hash != comparison_hash, "Exercise two different referenced sources");
    const auto expected = processing_history(original_hash, comparison_hash);
    check(std::ranges::equal(document.history, expected, [](const AnalysisLogEntry& saved, const AnalysisLogEntry& entry) {
        return saved.timestamp_utc == entry.timestamp_utc && saved.source_sha256 == entry.source_sha256 &&
            saved.operation == entry.operation && saved.parameters == entry.parameters;
    }), "Restore exact timestamps, source digests, operations and parameters in recorded order");
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 1") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip the ordered history in the existing manifest format");

    const auto html = render_html_report(document);
    const auto first = html.find("<h3>Spectrum &lt;FFT&gt; &amp; review</h3>");
    const auto second = html.find("<h3>Verify comparison recording</h3>");
    const auto third = html.find("<h3>Save case</h3>");
    check(html.find("<h2>Analysis history</h2><ol>") != std::string::npos && first < second && second < third && third != std::string::npos,
        "Show all processing operations in stored order, with escaped text");
    check(html.find("<dt>Timestamp (UTC)</dt><dd>2026-11-22T14:33:12.123456Z</dd>") != std::string::npos &&
        html.find("<dt>Source SHA-256</dt><dd><code>" + original_hash + "</code></dd>") != std::string::npos &&
        html.find("<dt>Source SHA-256</dt><dd><code>" + comparison_hash + "</code></dd>") != std::string::npos &&
        html.find("<code>window&lt;type&gt;</code></dt><dd><code>Hann &amp; 50% overlap</code>") != std::string::npos &&
        html.find("V\xC3\xA9rifi\xC3\xA9\r\n  second line") != std::string::npos,
        "Show the exact UTC timestamp, both source SHA-256 values and escaped multiline parameters");
    auto changed = document;
    changed.history.front().source_sha256 = std::string(64, '0');
    fails_with(ErrorCode::format, [&] { static_cast<void>(serialize_case(changed)); });
    std::cout << "Reopened the relocated case and restored the processing history in its original order\n";
}

void record_full_replay(const fs::path& directory) {
    fs::create_directories(directory);
    const fs::path original{"original.wav"};
    const fs::path other{"dtmf.wav"};
    write_source(directory / original);
    write_dtmf_source(directory / other);
    CaseDocument document;
    document.title = "Full case replay";
    for (const auto& relative : {original, other}) {
        auto source = register_source(directory / relative);
        source.path = relative;
        document.sources.push_back(std::move(source));
    }
    const auto& first = document.sources[0].sha256;
    const auto& second = document.sources[1].sha256;
    const AnalysisSlice original_slice{first, 0, {129, 1665}, {ChannelMode::average}};
    const AnalysisSlice dtmf_slice{second, 0, {dtmf_begin, dtmf_end}, {ChannelMode::single, 1}};
    document.excerpts.push_back(export_case_excerpt(document, directory, original_slice, "raw", "raw.wav"));
    document.excerpts.push_back(export_case_excerpt(document, directory, dtmf_slice, "spare", "spare.wav"));
    document.filtered_excerpts.push_back(record_case_filtered_excerpt(document, directory, original_slice,
        "filtered", {850, 1600}, "filtered.wav", "raw"));
    document.analyses.push_back(record_case_analysis(document, directory, original_slice, "levels", StatsSettings{}, "raw"));
    document.analyses.push_back(record_case_analysis(document, directory, dtmf_slice, "other-levels", StatsSettings{}));
    document.discontinuity_inspections.push_back(record_case_discontinuities(document, directory, first, "discontinuities"));
    document.comparisons.push_back(record_case_comparison(document, directory, first, second, "alignment"));
    document.encoding_inspections.push_back(record_case_wave_inspection(document, directory, second, "container"));
    document.lsb_inspections.push_back(record_case_lsb_inspection(document, directory, second, "lsb", FrameRange{0, 100}));
    document.enf_analyses.push_back(record_case_enf(document, directory, {first, 0, {0, total_frames}, {}}, "enf",
        {0.5, {49.9, 50.0, 50.1}}, {{50, 1, 1, 0.5, 8}, 3}));
    document.dtmf_analyses.push_back(record_case_dtmf(document, directory, dtmf_slice, "dtmf"));
    document.channel_stats.push_back(record_case_channel_stats(document, directory, second, 0, dtmf_slice.frames, "channels"));
    save_case(directory / "case.json", document);
    save_case_replay(directory / "replay-intact.json", replay_case(document, directory));
}

void reopen_full_replay(const fs::path& directory) {
    const auto manifest = directory / "case.json";
    auto document = load_case(manifest);
    const auto intact = load_case_replay(directory / "replay-intact.json");
    const auto intact_json = serialize_case_replay(intact);
    check(intact_json == serialize_case_replay(replay_case(manifest)) &&
        intact_json.find("\"format\": \"cy_audio_lab.case_replay\"") != std::string::npos &&
        intact_json.find("\"schema_version\": 1") != std::string::npos,
        "Restore the exported report after relocating the case and compare it against a fresh replay");
    fails_with(ErrorCode::unsupported, [] {
        static_cast<void>(parse_case_replay(R"({"format":"cy_audio_lab.case_replay","schema_version":99})"));
    });
    check(intact.matches_recorded && intact.files.size() == 5 && intact.analyses.size() == 12,
        "Verify every recorded file and replay all analyses and WAV derivations in the relocated intact case");
    check(std::ranges::all_of(intact.files, [](const CaseFileVerification& file) {
        return file.status == CaseFileStatus::verified && file.actual_sha256 == file.expected_sha256;
    }) && std::ranges::all_of(intact.analyses, [](const CaseAnalysisReplay& analysis) {
        return analysis.status == CaseReplayStatus::matched && analysis.input == ReplayInput::source && analysis.differences.empty();
    }), "Keep the verified SHA-256 and use the original when it is intact");

    const auto intact_html = render_html_report(document, intact);
    check(intact_html.find("<h2>Full case replay</h2>") != std::string::npos &&
        intact_html.find("Replay matches the recorded case</strong> &middot; 5/5 files verified &middot; 12/12 analyses matched") != std::string::npos &&
        intact_html.find("Measurement differences (") == std::string::npos &&
        render_html_report(document).find("<h2>Full case replay</h2>") == std::string::npos,
        "Include the complete result in the replay-aware HTML report");
    for (const auto& file : intact.files) {
        check(intact_html.find("<td>Verified</td><td>Expected <code>" + file.expected_sha256 +
            "</code><br>Observed <code>" + file.expected_sha256 + "</code>") != std::string::npos,
            "Show both complete SHA-256 values for each verified file");
    }
    for (const auto& analysis : intact.analyses) {
        check(intact_html.find(analysis.id + "<small>" + analysis.analyzer +
            "</small></th><td>Original source</td><td>Matched</td>") != std::string::npos,
            "Show the selected input and status for every reproduced analysis");
    }

    auto& changed_stats = std::get<SignalStats>(document.analyses[1].measurements);
    const auto original_stats = changed_stats;
    changed_stats.rms += 0.0625;
    ++changed_stats.full_scale_samples;
    changed_stats.dc_offset += 4e-13;
    save_case(manifest, document);
    const auto original = directory / document.sources[0].path;
    const auto filtered = directory / document.filtered_excerpts.front().relative_path;
    const auto spare = directory / document.excerpts[1].relative_path;
    const auto moved_spare = directory / "spare-away.wav";
    flip_byte(original, 44);
    flip_byte(filtered, 60);
    fs::rename(spare, moved_spare);

    const auto recomputed = replay_case(manifest);
    const auto modified_path = directory / "replay-modified.json";
    save_case_replay(modified_path, intact);
    save_case_replay(modified_path, recomputed);
    const auto manifest_sha256 = sha256(manifest);
    fails_with(ErrorCode::integrity, [&] { save_case_replay(manifest, recomputed); });
    check(sha256(manifest) == manifest_sha256, "Preserve the case manifest when saving a replay report to its path is attempted");
    const auto changed = load_case_replay(modified_path);
    const auto modified_json = serialize_case_replay(changed);
    check(modified_json == serialize_case_replay(recomputed) &&
        modified_json == serialize_case_replay(parse_case_replay(modified_json)) &&
        modified_json.find("\"actual_sha256\": null") != std::string::npos && modified_json.find("\"tolerance\": null") != std::string::npos,
        "Restore the modified report with a missing digest and an exact comparison encoded as null");
    check(!changed.matches_recorded && changed.files.size() == intact.files.size() && changed.analyses.size() == intact.analyses.size(),
        "Report the modified case and continue processing all independent records");
    const auto file = [&](std::string_view id) -> const CaseFileVerification& {
        const auto found = std::ranges::find(changed.files, id, &CaseFileVerification::id);
        check(found != changed.files.end(), "Find the per-file verification result");
        return *found;
    };
    const auto analysis = [&](std::string_view id) -> const CaseAnalysisReplay& {
        const auto found = std::ranges::find(changed.analyses, id, &CaseAnalysisReplay::id);
        check(found != changed.analyses.end(), "Find the per-analysis replay result");
        return *found;
    };
    const auto& changed_source = file(document.sources[0].sha256);
    check(changed_source.kind == CaseFileKind::source && changed_source.status == CaseFileStatus::mismatch &&
        changed_source.actual_sha256 == sha256(original) && changed_source.actual_sha256 != changed_source.expected_sha256,
        "Report both expected and observed SHA-256 for a same-size change to a source");
    check(file("filtered").kind == CaseFileKind::filtered_excerpt && file("filtered").status == CaseFileStatus::mismatch &&
        file("filtered").actual_sha256 == sha256(filtered) && file("raw").status == CaseFileStatus::verified &&
        file("spare").status == CaseFileStatus::missing && !file("spare").actual_sha256,
        "Distinguish a changed filtered WAV, a verified raw excerpt and a missing excerpt");
    check(analysis("raw").status == CaseReplayStatus::blocked && analysis("alignment").status == CaseReplayStatus::blocked &&
        analysis("enf").status == CaseReplayStatus::blocked && !analysis("alignment").input,
        "Block operations that require an unverifiable original, including two-source analyses");
    check(analysis("levels").status == CaseReplayStatus::matched && analysis("levels").input == ReplayInput::excerpt &&
        analysis("filtered").status == CaseReplayStatus::matched && analysis("filtered").input == ReplayInput::excerpt,
        "Reuse the verified linked excerpt and distinguish reproducibility from the state of the archived output");
    check(analysis("other-levels").status == CaseReplayStatus::mismatch && analysis("other-levels").input == ReplayInput::source &&
        !analysis("other-levels").detail.empty() && analysis("dtmf").status == CaseReplayStatus::matched &&
        analysis("spare").status == CaseReplayStatus::matched, "Report a changed measurement and still replay unaffected records");

    const auto& differences = analysis("other-levels").differences;
    check(differences.size() == 2 && analysis("alignment").differences.empty(),
        "List all differing fields, excluding values within tolerance and blocked replays");
    const auto rms = std::ranges::find(differences, "rms", &ReplayMeasurementDifference::field);
    const auto clipping = std::ranges::find(differences, "full_scale_samples", &ReplayMeasurementDifference::field);
    const auto used_tolerance = 1e-12 + 1e-9 * std::max(std::abs(changed_stats.rms), std::abs(original_stats.rms));
    check(rms != differences.end() && std::stod(rms->recorded_value) == changed_stats.rms &&
        std::stod(rms->recalculated_value) == original_stats.rms && rms->tolerance == used_tolerance,
        "Report both RMS values and the effective absolute-plus-relative tolerance");
    check(clipping != differences.end() && clipping->recorded_value == std::to_string(changed_stats.full_scale_samples) &&
        clipping->recalculated_value == std::to_string(original_stats.full_scale_samples) && !clipping->tolerance,
        "Report both clipping counts as an exact comparison");

    const auto modified_html = render_html_report(load_case(manifest), changed);
    check(modified_html.find("Replay found discrepancies</strong> &middot; 2/5 files verified &middot; 7/12 analyses matched") != std::string::npos,
        "Summarize changed files and analysis outcomes in the modified report");
    for (const auto* altered : {&changed_source, &file("filtered")}) {
        check(modified_html.find("<td>Mismatch</td><td>Expected <code>" + altered->expected_sha256 +
            "</code><br>Observed <code>" + *altered->actual_sha256 + "</code></td><td>" + altered->detail) != std::string::npos,
            "Show distinct expected and observed SHA-256 strings and the integrity diagnostic on the same row");
    }
    check(modified_html.find("spare.wav<small>Excerpt &middot; spare</small></th><td>Missing</td>") != std::string::npos &&
        modified_html.find("Expected <code>" + file("spare").expected_sha256 + "</code><br>Observed Unavailable</td><td>File not found")
            != std::string::npos,
        "Show the expected digest and the missing-file diagnostic when no digest was observed");
    check(modified_html.find("levels<small>signal_stats</small></th><td>Verified excerpt</td><td>Matched</td>") != std::string::npos &&
        modified_html.find("alignment<small>recording_comparison</small></th><td>&mdash;</td><td>Blocked</td><td>" + analysis("alignment").detail)
            != std::string::npos &&
        modified_html.find("other-levels<small>signal_stats</small></th><td>Original source</td><td>Mismatch</td><td>" +
            analysis("other-levels").detail) != std::string::npos,
        "Display the fallback input, blocked analysis and different measurement with their diagnostics");

    const auto rms_cells = "<code>rms</code></th><td><code>" + rms->recorded_value + "</code></td><td><code>" +
        rms->recalculated_value + "</code></td><td><code>";
    const auto rms_cells_begin = modified_html.find(rms_cells);
    check(modified_html.find("Measurement differences (2)") != std::string::npos && rms_cells_begin != std::string::npos &&
        std::stod(modified_html.substr(rms_cells_begin + rms_cells.size())) == used_tolerance &&
        modified_html.find("<code>full_scale_samples</code></th><td><code>" + clipping->recorded_value + "</code></td><td><code>" +
            clipping->recalculated_value + "</code></td><td>Exact</td>") != std::string::npos,
        "Render the field names, both values and the applied tolerances in the changed HTML report");

    auto escaped = changed;
    escaped.analyses.front().detail = "Diagnostic <text> & context";
    check(render_html_report(document, escaped).find("Diagnostic &lt;text&gt; &amp; context") != std::string::npos,
        "Escape replay diagnostics in the HTML report");
    const std::string legacy_text(1, static_cast<char>(0xe9));
    escaped.analyses.front().detail = legacy_text;
    auto changed_analysis = std::ranges::find(escaped.analyses, "other-levels", &CaseAnalysisReplay::id);
    check(changed_analysis != escaped.analyses.end() && !changed_analysis->differences.empty(), "Find the saved measurement differences");
    changed_analysis->differences.front().recorded_value = legacy_text;
    const auto legacy_json = serialize_case_replay(escaped);
    const auto restored = parse_case_replay(legacy_json);
    const auto legacy_analysis = std::ranges::find(restored.analyses, "other-levels", &CaseAnalysisReplay::id);
    check(legacy_json.find("\"bytes_hex\": \"e9\"") != std::string::npos && restored.analyses.front().detail == legacy_text &&
        legacy_analysis != restored.analyses.end() && !legacy_analysis->differences.empty() &&
        legacy_analysis->differences.front().recorded_value == legacy_text,
        "Preserve non-UTF-8 diagnostics and measurement values in exported replay reports");

    fs::rename(moved_spare, spare);
    flip_byte(filtered, 60);
    flip_byte(original, 44);
    const auto reopened = load_case(manifest);
    const auto archived = load_case_replay(modified_path);
    check(serialize_case_replay(archived) == modified_json && render_html_report(reopened, archived) == modified_html,
        "Read the saved replay after reopening without reevaluating restored or missing files");
    std::cout << "Reopened the full case and verified the JSON and HTML reports with matching and changed replay results\n";
}

void reopen(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    check(document.excerpts.size() == 1 && document.analyses.size() == 3, "Expected three saved analyses and one excerpt");
    check(serialize_case(document).find("\"schema_version\": 2") != std::string::npos, "Expected schema v2");
    const auto& excerpt = document.excerpts.front();
    check(excerpt.relative_path.is_relative() && verify_case_excerpt(directory, excerpt), "Verify excerpt after reopen");
    const auto& slice = excerpt.slice;
    check(slice.frames.begin == selection.begin && slice.frames.end == selection.end && slice.channel.mode == ChannelMode::difference,
        "Reopen precise source coordinates and channel mode");
    for (const auto& item : document.analyses) {
        check(item.analyzer.revision == 1 && !item.analyzer.library_version.empty() && item.analyzer.decoder_version == ffmpeg_version(),
            "Reopen analyzer, library and decoder versions");
        check(replay_case_analysis(document, directory, item.id).matches_recorded, "Rerun analysis from source");
        check(replay_case_analysis(document, directory, item.id, ReplayInput::excerpt).matches_recorded, "Rerun analysis from verified excerpt");
    }
    const auto& stats = std::get<SignalStats>(document.analyses[0].measurements);
    check(std::get<StatsSettings>(document.analyses[0].settings).full_scale_threshold == 0.625
        && stats.frames == selection.end - selection.begin && stats.full_scale_samples == saturated.end - saturated.begin,
        "Reopen overridden threshold and reproduce sample count");
    const auto& fft = std::get<FourierOptions>(document.analyses[1].settings);
    check(fft.window_size == 1024 && fft.hop_size == 256 && fft.window == Window::hamming && fft.scale == SpectralScale::power_density,
        "Reopen the complete Fourier settings");
    const auto& findings = std::get<std::vector<Finding>>(document.analyses[2].measurements);
    check(std::ranges::any_of(findings, [](const auto& event) {
        return event.kind == FindingKind::full_scale && event.frames.begin == saturated.begin && event.frames.end == saturated.end;
    }), "Retain finding location in source frames after excerpt replay");

    auto changed = document;
    std::get<SignalStats>(changed.analyses.front().measurements).rms += 0.03;
    check(!replay_case_analysis(changed, directory, "stats").matches_recorded, "Numerical mismatch must appear in replay result");
    changed = document;
    changed.analyses.front().analyzer.decoder_version = "previous decoder";
    const auto version_change = replay_case_analysis(changed, directory, "stats");
    check(version_change.matches_recorded && version_change.executed_with.decoder_version == ffmpeg_version(),
        "A compatible revision can run with a different decoder version and report the runtime used");
    changed.analyses.front().analyzer.revision += 1;
    fails_with(ErrorCode::unsupported, [&] { static_cast<void>(replay_case_analysis(changed, directory, "stats")); });

    flip_byte(directory / document.sources.front().path, 45);
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_analysis(document, directory, "stats")); });
    check(replay_case_analysis(document, directory, "stats", ReplayInput::excerpt).matches_recorded,
        "Replay from a verified excerpt independently of an altered source");
    flip_byte(directory / excerpt.relative_path, 60);
    check(!verify_case_excerpt(directory, excerpt), "SHA-256 must detect a same-size excerpt alteration");
    fails_with(ErrorCode::integrity, [&] {
        static_cast<void>(replay_case_analysis(document, directory, "stats", ReplayInput::excerpt));
    });
    std::cout << "Reopened manifest in a fresh process, reproduced stats, FFT and markers from both inputs, rejected altered files\n";
}

constexpr SpeechDetectionThresholds speech_thresholds{0.17, 0.93};

void record_speech(const fs::path& directory, const ModelStore& store, const fs::path& model_file, const fs::path& fixture) {
    const auto& model = speech_detector_model();
    check(sha256(model_file) == model.sha256, "Use the pinned AASIST model for the case test");
    static_cast<void>(store.install(model, model_file));
    fs::create_directories(directory);
    const fs::path relative = "speech.wav";
    if (fixture.empty()) write_source(directory / relative);
    else fs::copy_file(fixture, directory / relative);

    auto source = register_source(directory / relative);
    const auto decoded = decode(source.path);
    source.path = relative;
    const auto rate = static_cast<std::uint64_t>(decoded.audio.sample_rate);
    const auto offset = rate / 32;
    const auto end = std::min(decoded.audio.view().frame_count(), offset + rate * 3 / 2);
    check(end >= offset + rate, "Speech fixture needs at least one second after the selection offset");

    CaseDocument document;
    document.title = "Speech detection replay";
    document.sources.push_back(source);
    const AnalysisSlice slice{source.sha256, decoded.result.track.stream_index, {offset, end}, {ChannelMode::average}};
    document.excerpts.push_back(export_case_excerpt(document, directory, slice, "speech-clip", "excerpt.wav"));
    document.speech_detections.push_back(record_case_speech_detection(document, directory, store, slice, "voice",
        {speech_thresholds, "speech-clip", false}));
    const auto& recorded = document.speech_detections.front();
    check(recorded.result.score && recorded.result.segments.size() == 1 &&
        recorded.result.segments.front().frames.begin == offset &&
        recorded.result.segments.front().frames.end == end, "Record a real AASIST score at precise source coordinates");
    save_case(directory / "case.json", document);
    std::ofstream(directory / "report.html", std::ios::binary) << render_html_report(document);
    std::cout << "Recorded AASIST score " << *recorded.result.score << " using SHA-256 " << recorded.model_sha256 << '\n';
}

void reopen_speech(const fs::path& directory, const ModelStore& store) {
    const auto document = load_case(directory / "case.json");
    const auto full = replay_case(document, directory, &store);
    check(full.matches_recorded && full.analyses.size() == 2, "Include speech inference and the archived WAV derivation in full replay");
    const auto no_store = parse_case_replay(serialize_case_replay(replay_case(directory / "case.json")));
    const auto speech = std::ranges::find(no_store.analyses, "voice", &CaseAnalysisReplay::id);
    check(!no_store.matches_recorded && speech != no_store.analyses.end() && speech->status == CaseReplayStatus::unavailable &&
        speech->error == ErrorCode::unsupported && no_store.analyses.front().status == CaseReplayStatus::matched,
        "Report the missing model store without blocking unrelated replay");
    check(render_html_report(document, no_store).find(
        "voice<small>synthetic_speech</small></th><td>Original source</td><td>Unavailable</td><td>" + speech->detail) != std::string::npos,
        "Show the unavailable analyzer and its replay diagnostic in HTML");
    check(document.speech_detections.size() == 1 && document.excerpts.size() == 1, "Reopen the saved speech detection");
    const auto& saved = document.speech_detections.front();
    const auto& model = speech_detector_model();
    check(saved.model_id == model.id && saved.model_version == model.version && saved.model_sha256 == model.sha256 &&
        saved.thresholds.lower == speech_thresholds.lower && saved.thresholds.higher == speech_thresholds.higher &&
        !saved.onnx_runtime_version.empty() && saved.result.score, "Round-trip thresholds, model identity and score");
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 4") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip the v4 case manifest");
    const auto html = render_html_report(document);
    check(html.find("Synthetic speech detection") != std::string::npos && html.find(model.version) != std::string::npos &&
        html.find(model.sha256) != std::string::npos && html.find("0.17") != std::string::npos &&
        html.find("0.93") != std::string::npos && html.find("Score</dt>") != std::string::npos,
        "Show speech score, thresholds, model version and model SHA-256 in HTML");

    for (const auto input : {ReplayInput::source, ReplayInput::excerpt}) {
        const auto replayed = replay_case_speech_detection(document, directory, store, "voice", input);
        check(replayed.matches_recorded && replayed.analysis.model_sha256 == saved.model_sha256 &&
            replayed.onnx_runtime_version == saved.onnx_runtime_version &&
            replayed.executed_with.revision == saved.analyzer.revision &&
            replayed.analysis.frames.begin == saved.slice.frames.begin, "Rerun the ONNX model in the relocated case");
    }

    auto changed = document;
    auto& entry = changed.speech_detections.front();
    const double score = *saved.result.score;
    if (score > 0 && score < 1) {
        const bool was_high = saved.result.assessment == ModelAssessment::higher_score;
        entry.thresholds = was_high ? SpeechDetectionThresholds{(1 + score) / 2, 1} : SpeechDetectionThresholds{0, score / 2};
        const auto different = replay_case_speech_detection(changed, directory, store, "voice");
        check(!different.matches_recorded && different.analysis.result.assessment ==
            (was_high ? ModelAssessment::lower_score : ModelAssessment::higher_score),
            "Use the saved thresholds to reclassify the score");
    }
    entry.model_version += "-unavailable";
    fails_with(ErrorCode::unsupported, [&] {
        static_cast<void>(replay_case_speech_detection(changed, directory, store, "voice"));
    });
    fails_with(ErrorCode::integrity, [&] {
        static_cast<void>(replay_case_speech_detection(document, directory, ModelStore(directory / "empty-cache"), "voice"));
    });

    const auto installed = store.installed(model);
    check(installed.has_value(), "Find the verified cache artifact");
    flip_byte(*installed, 0);
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_speech_detection(document, directory, store, "voice")); });
    flip_byte(*installed, 0);
    const auto source = directory / document.sources.front().path;
    flip_byte(source, 45);
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_speech_detection(document, directory, store, "voice")); });
    flip_byte(source, 45);
    std::cout << "Reopened in a fresh process, reproduced detection from both inputs, rejected altered model and audio\n";
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 3) throw std::runtime_error("Expected a command and case directory");
        const std::string_view command(argv[1]);
        const fs::path directory(argv[2]);
        if (argc == 3 && command == "--record") record(directory);
        else if (argc == 3 && command == "--reopen") reopen(directory);
        else if (argc == 3 && command == "--record-lsb") record_lsb(directory);
        else if (argc == 3 && command == "--reopen-lsb") reopen_lsb(directory);
        else if (argc == 3 && command == "--record-enf") record_enf(directory);
        else if (argc == 3 && command == "--reopen-enf") reopen_enf(directory);
        else if (argc == 3 && command == "--record-dtmf") record_dtmf(directory);
        else if (argc == 3 && command == "--reopen-dtmf") reopen_dtmf(directory);
        else if (argc == 3 && command == "--record-spectrogram") record_spectrogram(directory);
        else if (argc == 3 && command == "--reopen-spectrogram") reopen_spectrogram(directory);
        else if (argc == 3 && command == "--record-waveform") record_waveform(directory);
        else if (argc == 3 && command == "--reopen-waveform") reopen_waveform(directory);
        else if (argc == 3 && command == "--record-spectral-peaks") record_spectral_peaks(directory);
        else if (argc == 3 && command == "--reopen-spectral-peaks") reopen_spectral_peaks(directory);
        else if (argc == 3 && command == "--record-filtered-excerpt") record_filtered_excerpt(directory);
        else if (argc == 3 && command == "--reopen-filtered-excerpt") reopen_filtered_excerpt(directory);
        else if (argc == 3 && command == "--record-channel-stats") record_channel_stats(directory);
        else if (argc == 3 && command == "--reopen-channel-stats") reopen_channel_stats(directory);
        else if (argc == 3 && command == "--record-channel-excerpts") record_channel_excerpts(directory);
        else if (argc == 3 && command == "--reopen-channel-excerpts") reopen_channel_excerpts(directory);
        else if (argc == 3 && command == "--record-welch") record_welch(directory);
        else if (argc == 3 && command == "--reopen-welch") reopen_welch(directory);
        else if (argc == 3 && command == "--record-anomalies") record_anomalies(directory);
        else if (argc == 3 && command == "--reopen-anomalies") reopen_anomalies(directory);
        else if (argc == 3 && command == "--record-annotations") record_annotations(directory);
        else if (argc == 3 && command == "--reopen-annotations") reopen_annotations(directory);
        else if (argc == 3 && command == "--record-history") record_history(directory);
        else if (argc == 3 && command == "--reopen-history") reopen_history(directory);
        else if (argc == 3 && command == "--record-full-replay") record_full_replay(directory);
        else if (argc == 3 && command == "--reopen-full-replay") reopen_full_replay(directory);
        else if ((argc == 5 || argc == 6) && command == "--record-speech") {
            record_speech(directory, ModelStore(argv[3]), argv[4], argc == 6 ? fs::path(argv[5]) : fs::path{});
        } else if (argc == 4 && command == "--reopen-speech") {
            reopen_speech(directory, ModelStore(argv[3]));
        } else {
            throw std::runtime_error("Unknown case test command or incorrect arguments");
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
