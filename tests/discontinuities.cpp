#include <cy_audio_lab/evidence.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <numbers>
#include <thread>

using namespace cy::audio;

namespace {

constexpr unsigned int rate = 48000;
constexpr unsigned int end_frame = 6 * rate;
constexpr unsigned int cut_begin = 72480;
constexpr unsigned int cut_end = 177600;
constexpr unsigned int pause_frame = 2 * rate;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class Function>
void fails_with(ErrorCode code, const Function& function) {
    try {
        function();
    } catch (const Error& error) {
        if (error.code() == code) return;
        throw;
    }
    throw std::runtime_error("Expected discontinuity replay to fail");
}

void write_le(std::ostream& output, unsigned int value, unsigned int bytes) {
    for (unsigned int i = 0; i < bytes; ++i) output.put(static_cast<char>((value >> (i * 8)) & 255));
}

std::array<int, 2> source_samples(unsigned int frame) {
    const double t = static_cast<double>(frame) / rate;
    const double p = std::clamp((t - 2.02) / 1.08, 0.0, 1.0);
    const double blend = p * p * (3 - 2 * p);
    const double slow_amp = 0.97 + 0.03 * std::sin(2 * std::numbers::pi * 0.7 * t);
    const auto wave = [t](double hz) { return std::sin(2 * std::numbers::pi * hz * t); };
    const double low = (1 - blend) * (0.050 * wave(217) + 0.015 * wave(433));
    const double high = blend * (0.37 * wave(3209) + 0.08 * wave(4753));
    return {static_cast<int>(32768 * slow_amp * (low + high)), static_cast<int>(32768 * slow_amp * (low - high))};
}

void append_range(std::vector<int>& pcm, unsigned int begin, unsigned int end) {
    for (unsigned int i = begin; i < end; ++i) {
        const auto sample = source_samples(i);
        pcm.insert(pcm.end(), sample.begin(), sample.end());
    }
}

void write_wave(const std::filesystem::path& path, std::span<const int> pcm) {
    const auto bytes = static_cast<unsigned int>(pcm.size() * 2);
    std::ofstream output(path, std::ios::binary);
    output << "RIFF";
    write_le(output, 36 + bytes, 4);
    output << "WAVEfmt ";
    write_le(output, 16, 4);
    write_le(output, 1, 2);
    write_le(output, 2, 2);
    write_le(output, rate, 4);
    write_le(output, rate * 4, 4);
    write_le(output, 4, 2);
    write_le(output, 16, 2);
    output << "data";
    write_le(output, bytes, 4);
    for (const auto sample : pcm) write_le(output, static_cast<unsigned int>(sample), 2);
    output.close();
    check(static_cast<bool>(output), "Cannot write WAV fixture");
}

void prepare(const std::filesystem::path& folder) {
    std::vector<int> pcm;
    pcm.reserve(2 * end_frame);
    append_range(pcm, 0, end_frame);
    write_wave(folder / "original.wav", pcm);
    pcm.clear();
    append_range(pcm, 0, cut_begin);
    append_range(pcm, cut_end, end_frame);
    write_wave(folder / "cut.wav", pcm);

    pcm.clear();
    append_range(pcm, 0, pause_frame);
    const auto stopped = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(1250));
    const auto resumed = std::chrono::steady_clock::now();
    const auto pause = std::chrono::duration<double>(resumed - stopped).count();
    const auto elapsed_frames = static_cast<unsigned int>(std::lround(pause * rate));
    check(elapsed_frames >= rate && elapsed_frames < end_frame - pause_frame, "Unexpected pause duration in fixture");
    append_range(pcm, pause_frame + elapsed_frames, end_frame);
    write_wave(folder / "pause-pcm.wav", pcm);
    std::ofstream manifest(folder / "pause-seconds.txt");
    manifest.imbue(std::locale::classic());
    manifest << std::fixed << std::setprecision(9) << static_cast<double>(elapsed_frames) / rate << '\n';
    manifest.close();
    check(static_cast<bool>(manifest), "Cannot write pause measurement");
}

DiscontinuityReport examine(const std::filesystem::path& folder, const char* name) {
    auto result = inspect_discontinuities(folder / name);
    check(result.source.end == DecodeEnd::end_of_file && result.source.track.sample_rate == rate, "Fixture decode failed");
    check(result.decoded_blocks >= result.timestamped_blocks && result.timestamped_blocks > result.timestamp_comparisons
        && result.timestamp_comparisons > 0, "Fixture has no comparable timestamps");
    std::cout << name << "  " << result.events.size() << " marker(s)\n";
    for (const auto& event : result.events) {
        std::cout << "  frame=" << event.frame << " timestamp_delta=" << (event.timestamp ? event.timestamp->delta_seconds : 0)
            << " signal_changes=" << (event.signal ? event.signal->changes.size() : 0) << '\n';
        if (event.signal) {
            for (const auto& change : event.signal->changes) {
                std::cout << "    kind=" << static_cast<int>(change.kind) << " channel=" << change.channel
                    << " before=" << change.before << " after=" << change.after << '\n';
            }
        }
    }
    return result;
}

void verify(const std::filesystem::path& folder) {
    const auto original = examine(folder, "original.wav");
    const auto cut = examine(folder, "cut.wav");
    const auto paused = examine(folder, "pause.mkv");
    const auto aac = examine(folder, "reencoded.m4a");
    const auto mp3 = examine(folder, "reencoded.mp3");
    check(original.events.empty() && original.source.frames_decoded == end_frame, "Continuous original should have no marker");
    check(cut.events.size() == 1 && !cut.events.front().timestamp && cut.events.front().signal,
        "Rewritten timestamps must leave a signal marker for the cut");
    const auto& splice = cut.events.front();
    check(std::abs(static_cast<double>(splice.frame) / rate - static_cast<double>(cut_begin) / rate) <= 0.025,
        "Signal cut did not localize within one window");
    check(std::ranges::any_of(splice.signal->changes, [](const auto& change) { return change.kind == SignalChangeKind::channel_correlation; }),
        "The cut should expose the known stereo coherence change");

    std::ifstream manifest(folder / "pause-seconds.txt");
    manifest.imbue(std::locale::classic());
    double pause = 0;
    check(static_cast<bool>(manifest >> pause), "Cannot read pause measurement");
    check(paused.events.size() == 1 && paused.events.front().timestamp && paused.events.front().signal,
        "The recorder pause should produce a single corroborated marker");
    check(paused.events.front().frame == pause_frame && std::abs(paused.events.front().timestamp->delta_seconds - pause) < 0.002,
        "Pause timestamp should match the measured capture pause within one container tick");
    check(aac.events.empty() && mp3.events.empty(), "A straight re-encode should have no marker on this fixture");

    DiscontinuityOptions limited;
    limited.decode.max_frames = cut_begin - rate / 10;
    const auto prefix = inspect_discontinuities(folder / "cut.wav", limited);
    check(prefix.events.empty() && prefix.source.end == DecodeEnd::frame_limit, "Frame limit should exclude the edit");
    limited.decode.max_frames = pause_frame + rate / 100;
    const auto partial_pause = inspect_discontinuities(folder / "pause.mkv", limited);
    check(partial_pause.events.size() == 1 && partial_pause.events.front().timestamp && !partial_pause.events.front().signal,
        "A timestamp gap should survive when the signal lacks enough context after it");
}

DiscontinuityOptions case_options() {
    return {.timestamp_tolerance_seconds = 0.018, .signal_window_seconds = 0.024, .level_change_db = 11.5,
        .high_frequency_change_db = 11.25, .channel_correlation_change = 0.52, .sample_jump_ratio = 11.8,
        .minimum_sample_jump = 0.055, .minimum_signal_dbfs = -58};
}

void record_case(const std::filesystem::path& folder) {
    CaseDocument document;
    document.title = "Discontinuity replay";
    for (const auto* name : {"pause.mkv", "cut.wav", "original.wav"}) {
        auto source = register_source(folder / name);
        source.path = name;
        document.sources.push_back(std::move(source));
    }

    const auto options = case_options();
    document.discontinuity_inspections.push_back(record_case_discontinuities(
        document, folder, document.sources[0].sha256, "pause", options));
    document.discontinuity_inspections.push_back(record_case_discontinuities(
        document, folder, document.sources[1].sha256, "cut", options));
    document.discontinuity_inspections.push_back(record_case_discontinuities(
        document, folder, document.sources[2].sha256, "continuous", options));
    auto limited = options;
    limited.decode.stream_index = document.discontinuity_inspections.front().report.source.track.stream_index;
    limited.decode.max_frames = pause_frame + rate / 100;
    document.discontinuity_inspections.push_back(record_case_discontinuities(
        document, folder, document.sources[0].sha256, "limited", limited));
    limited.decode.max_frames = 0;
    document.discontinuity_inspections.push_back(record_case_discontinuities(
        document, folder, document.sources[0].sha256, "empty", limited));
    save_case(folder / "case.json", document);
}

void reopen_case(const std::filesystem::path& folder) {
    const auto document = load_case(folder / "case.json");
    const auto& records = document.discontinuity_inspections;
    check(records.size() == 5, "Read all saved discontinuity inspections");
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 5") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip the recorded discontinuity evidence");
    const auto html = render_html_report(document);
    check(html.find("Timestamp and signal evidence by frame") != std::string::npos &&
        html.find("timestamp_tolerance_seconds") != std::string::npos &&
        html.find("expected_seconds") != std::string::npos && html.find("observed_seconds") != std::string::npos &&
        html.find("context_begin_frame") != std::string::npos && html.find("channel_correlation") != std::string::npos,
        "Expose the thresholds, frame positions, timestamps and signal changes in HTML");

    const auto options = case_options();
    const auto& saved = records[0].options;
    check(saved.timestamp_tolerance_seconds == options.timestamp_tolerance_seconds &&
        saved.signal_window_seconds == options.signal_window_seconds && saved.level_change_db == options.level_change_db &&
        saved.high_frequency_change_db == options.high_frequency_change_db &&
        saved.channel_correlation_change == options.channel_correlation_change && saved.sample_jump_ratio == options.sample_jump_ratio &&
        saved.minimum_sample_jump == options.minimum_sample_jump && saved.minimum_signal_dbfs == options.minimum_signal_dbfs,
        "Restore all eight discontinuity thresholds and window settings");
    const auto& pause = records[0].report.events;
    const auto& cut = records[1].report.events;
    const auto& limited = records[3].report.events;
    check(pause.size() == 1 && pause.front().timestamp && pause.front().signal && pause.front().frame == pause_frame &&
        pause.front().timestamp->delta_seconds > 1 && !pause.front().signal->changes.empty(),
        "Persist the corroborated discontinuity at the measured pause");
    check(cut.size() == 1 && !cut.front().timestamp && cut.front().signal, "Preserve signal-only evidence");
    check(records[2].report.events.empty(), "Preserve a continuous result");
    check(limited.size() == 1 && limited.front().timestamp && !limited.front().signal &&
        records[3].options.decode.max_frames == pause_frame + rate / 100 &&
        records[3].report.source.end == DecodeEnd::frame_limit && records[3].report.source.frames_decoded == pause_frame + rate / 100,
        "Preserve timestamp-only evidence at a recorded decode limit");
    check(records[4].options.decode.max_frames == 0 && records[4].report.events.empty() &&
        records[4].report.source.frames_decoded == 0 && records[4].report.source.end == DecodeEnd::frame_limit,
        "Preserve the zero-frame decode limit");
    for (const auto& record : records) {
        const auto replay = replay_case_discontinuities(document, folder, record.id);
        check(record.options.decode.stream_index == record.report.source.track.stream_index && replay.matches_recorded &&
            replay.executed_with.revision == record.analyzer.revision && replay.executed_with.decoder_version == ffmpeg_version(),
            "Recompute the decoded frame positions and evidence from the relocated original");
    }

    auto changed = document;
    changed.discontinuity_inspections[0].options.timestamp_tolerance_seconds = pause.front().timestamp->delta_seconds + 1;
    const auto replay = replay_case_discontinuities(changed, folder, "pause");
    check(!replay.matches_recorded && std::ranges::none_of(replay.report.events, [](const auto& event) { return event.timestamp.has_value(); }),
        "Apply the persisted timestamp tolerance at replay");
    changed = document;
    changed.discontinuity_inspections[0].report.events.front().signal->changes.front().after += 1;
    check(!replay_case_discontinuities(changed, folder, "pause").matches_recorded, "Compare signal evidence at replay");
    changed = document;
    changed.discontinuity_inspections[0].report.events.front().timestamp->observed_seconds += 0.1;
    check(!replay_case_discontinuities(changed, folder, "pause").matches_recorded, "Compare timestamp evidence at replay");

    std::fstream original(folder / document.sources[0].path, std::ios::binary | std::ios::in | std::ios::out);
    const auto byte = original.get();
    check(byte != std::char_traits<char>::eof(), "Read input byte for the integrity check");
    original.seekp(0).put(static_cast<char>(byte ^ 1));
    original.close();
    check(static_cast<bool>(original), "Alter the source without changing its size");
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_discontinuities(document, folder, "pause")); });
    std::cout << "Reopened the relocated case and replayed timestamp and signal evidence. Altered source rejected.\n";
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::runtime_error("Expected a command and fixture directory");
        if (std::string_view(argv[1]) == "--prepare") prepare(argv[2]);
        else if (std::string_view(argv[1]) == "--check") verify(argv[2]);
        else if (std::string_view(argv[1]) == "--record-case") record_case(argv[2]);
        else if (std::string_view(argv[1]) == "--reopen-case") reopen_case(argv[2]);
        else throw std::runtime_error("Unknown test command");
    } catch (const std::exception& failure) {
        std::cerr << failure.what() << '\n';
        return 1;
    }
}
