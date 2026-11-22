#include <cy_audio_lab/evidence.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numbers>
#include <random>

using namespace cy::audio;

namespace {

namespace fs = std::filesystem;

constexpr int rate = 48000;
constexpr std::size_t shift = 20643;
constexpr std::size_t cut_begin = 102247;
constexpr std::size_t cut_end = 135013;
constexpr std::size_t addition_at = 216983;
constexpr std::size_t addition_length = 22117;
constexpr std::size_t repetition_at = 296659;
constexpr std::size_t repeated_begin = 36779;
constexpr std::size_t repeated_end = 67321;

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
    throw std::runtime_error("Expected case comparison to fail");
}

AudioBuffer fixture(std::uint32_t seed, std::size_t frames) {
    std::mt19937 random(seed);
    float filtered = 0;
    AudioBuffer result{{}, rate, 1};
    result.interleaved.reserve(frames);
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const auto noise = static_cast<float>(static_cast<double>(random()) / std::mt19937::max() - 0.5);
        filtered = 0.87F * filtered + 0.13F * noise;
        const double t = static_cast<double>(frame) / rate;
        const double level = 0.7 + 0.22 * std::sin(2 * std::numbers::pi * 2.1 * t);
        const double waveform = 0.10 * std::sin(2 * std::numbers::pi * (147 * t + 15 * t * t)) + 0.63 * filtered;
        result.interleaved.push_back(static_cast<float>(level * waveform));
    }
    return result;
}

void append(AudioBuffer& buffer, AudioView data, std::size_t begin, std::size_t end) {
    const auto range = data.interleaved.subspan(begin, end - begin);
    buffer.interleaved.insert(buffer.interleaved.end(), range.begin(), range.end());
}

void write_le(std::ostream& output, std::uint32_t value, unsigned int bytes) {
    for (unsigned int i = 0; i < bytes; ++i) output.put(static_cast<char>((value >> (i * 8)) & 255));
}

void write_wav(const std::filesystem::path& file, AudioView input) {
    const auto bytes = static_cast<std::uint32_t>(input.interleaved.size() * 2);
    const auto sample_rate = static_cast<std::uint32_t>(input.sample_rate);
    std::ofstream output(file, std::ios::binary);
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
    for (float value : input.interleaved) write_le(output, static_cast<std::uint32_t>(static_cast<int>(std::lround(value * 32767))), 2);
    output.close();
    check(static_cast<bool>(output), "Cannot write comparison fixture");
}

bool matches_range(const std::optional<FrameRange>& actual, std::size_t begin, std::size_t end, int native_rate) {
    if (!actual) return false;
    const auto close = [native_rate](std::uint64_t observed, std::size_t expected) {
        return std::abs(static_cast<double>(observed) / native_rate - static_cast<double>(expected) / rate) < 0.026;
    };
    return close(actual->begin, begin) && close(actual->end, end);
}

void verify_edits(const ComparisonReport& report, int compared_rate) {
    check(report.reference_sample_rate == rate && report.compared_sample_rate == compared_rate, "Return both native rates");
    std::cout << "Offset " << report.initial_offset_seconds.value_or(0) << " / spans " << report.aligned.size() << "\n";
    for (const auto& part : report.aligned) {
        std::cout << "  match " << static_cast<double>(part.reference.begin) / rate << '-'
            << static_cast<double>(part.reference.end) / rate << " -> " << static_cast<double>(part.compared.begin) / compared_rate
            << '-' << static_cast<double>(part.compared.end) / compared_rate << " r=" << part.correlation << '\n';
    }
    for (const auto& change : report.changes) {
        std::cout << "  change " << static_cast<int>(change.kind);
        if (change.reference) std::cout << " ref=" << static_cast<double>(change.reference->begin) / rate << '-'
            << static_cast<double>(change.reference->end) / rate;
        if (change.compared) std::cout << " copy=" << static_cast<double>(change.compared->begin) / compared_rate << '-'
            << static_cast<double>(change.compared->end) / compared_rate;
        std::cout << '\n';
    }
    check(report.initial_offset_seconds && std::abs(*report.initial_offset_seconds - static_cast<double>(shift) / rate) < 0.002,
        "Initial offset incorrect");
    check(report.aligned.size() == 4 && report.changes.size() == 4, "Unexpected number of matched spans or changes");
    for (std::size_t i = 1; i < report.aligned.size(); ++i) {
        check(report.aligned[i - 1].reference.end <= report.aligned[i].reference.begin
            && report.aligned[i - 1].compared.end <= report.aligned[i].compared.begin, "Alignment must preserve both orders");
    }
    const auto has = [&](ComparisonChangeKind kind, auto predicate) {
        return std::ranges::any_of(report.changes, [&](const auto& change) { return change.kind == kind && predicate(change); });
    };
    check(has(ComparisonChangeKind::missing, [](const auto& change) {
        return !change.compared && matches_range(change.reference, cut_begin, cut_end, rate);
    }), "Missing passage not localized");
    check(has(ComparisonChangeKind::added, [compared_rate](const auto& change) {
        return !change.reference && matches_range(change.compared, 0, shift, compared_rate);
    }), "Leading offset interval not localized");
    const auto added = shift + addition_at - (cut_end - cut_begin);
    check(has(ComparisonChangeKind::added, [=](const auto& change) {
        return !change.reference && matches_range(change.compared, added, added + addition_length, compared_rate);
    }), "Added passage not localized");
    const auto repeated = shift + repetition_at - (cut_end - cut_begin) + addition_length;
    check(has(ComparisonChangeKind::repeated, [=](const auto& change) {
        return change.correlation && *change.correlation >= 0.90
            && matches_range(change.reference, repeated_begin, repeated_end, rate)
            && matches_range(change.compared, repeated, repeated + repeated_end - repeated_begin, compared_rate);
    }), "Repeated passage or its source not localized");
}

void test(const std::filesystem::path& folder) {
    const auto reference = fixture(73, 9 * rate);
    const auto addition = fixture(167, addition_length);
    AudioBuffer edited{std::vector<float>(shift, 0.0F), rate, 1};
    append(edited, reference.view(), 0, cut_begin);
    append(edited, reference.view(), cut_end, addition_at);
    append(edited, addition.view(), 0, addition_length);
    append(edited, reference.view(), addition_at, repetition_at);
    append(edited, reference.view(), repeated_begin, repeated_end);
    append(edited, reference.view(), repetition_at, reference.view().frame_count());
    for (auto& value : edited.interleaved) value = 0.46F * value + 0.007F;

    const auto different_rate = resample(edited.view(), 44100);
    const auto original_path = folder / "original.wav";
    const auto copy_path = folder / "edited.wav";
    write_wav(original_path, reference.view());
    write_wav(copy_path, different_rate.view());
    verify_edits(compare_recordings(original_path, copy_path), 44100);

    // Cropping the start makes the offset negative and leaves no addition in the copy.
    const AudioView trimmed{reference.view().interleaved.subspan(shift), rate, 1};
    const auto crop = compare_recordings(reference.view(), trimmed);
    check(crop.initial_offset_seconds && std::abs(*crop.initial_offset_seconds + static_cast<double>(shift) / rate) < 0.002,
        "Negative offset incorrect");
    check(crop.aligned.size() == 1 && crop.changes.size() == 1 && crop.changes.front().kind == ComparisonChangeKind::missing,
        "Unexpected results on a cropped copy");
    check(matches_range(crop.changes.front().reference, 0, shift, rate), "Cropped start not localized");

    AudioBuffer padded{std::vector<float>(rate / 4), rate, 1};
    append(padded, reference.view(), rate, 3 * rate);
    padded.interleaved.resize(padded.interleaved.size() + rate / 4);
    const auto identical = compare_recordings(padded.view(), padded.view());
    check(identical.initial_offset_seconds == 0 && identical.aligned.size() == 1 && identical.changes.empty(),
        "Shared leading and trailing silence must not turn into edits");

    AudioBuffer silence{std::vector<float>(2 * rate), rate, 1};
    const auto unaligned = compare_recordings(silence.view(), silence.view());
    check(!unaligned.initial_offset_seconds && unaligned.aligned.empty() && unaligned.changes.empty(),
        "Silence is ambiguous and should not be reported as an edit");
}

ComparisonOptions case_options() {
    return {.reference_channel = {ChannelMode::single}, .analysis_sample_rate = 10000,
        .minimum_correlation = 0.91, .minimum_match_seconds = 0.215, .minimum_change_seconds = 0.115};
}

void record_case(const fs::path& folder) {
    fs::create_directories(folder);
    test(folder);

    CaseDocument document;
    document.title = "Recording comparison replay";
    for (const auto* name : {"original.wav", "edited.wav"}) {
        auto source = register_source(folder / name);
        source.path = name;
        document.sources.push_back(std::move(source));
    }
    const auto& original = document.sources[0].sha256;
    const auto& edited = document.sources[1].sha256;
    document.comparisons.push_back(record_case_comparison(document, folder, original, edited, "edited", case_options(),
        {0, 9 * rate}, {{}, 500000}));
    document.comparisons.push_back(record_case_comparison(document, folder, original, edited, "empty", case_options(),
        {{}, 0}));
    document.discontinuity_inspections.push_back(record_case_discontinuities(document, folder, original, "continuity"));
    save_case(folder / "case.json", document);
}

void flip_first_byte(const fs::path& path) {
    std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
    const auto byte = file.get();
    check(byte != std::char_traits<char>::eof(), "Read source byte for integrity check");
    file.seekp(0).put(static_cast<char>(byte ^ 1));
    file.close();
    check(static_cast<bool>(file), "Modify the source without changing its size");
}

void reopen_case(const fs::path& folder) {
    const auto document = load_case(folder / "case.json");
    check(document.comparisons.size() == 2, "Reopen both saved comparisons");
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 6") != std::string::npos && serialize_case(parse_case(json)) == json,
        "Round-trip alignment and changes in schema v6");
    const auto html = render_html_report(document);
    const auto& saved = document.comparisons.front();
    check(html.find("Alignment and changes in native frames") != std::string::npos &&
        html.find("minimum_match_seconds") != std::string::npos && html.find("initial_offset_seconds") != std::string::npos &&
        html.find("begin_frame") != std::string::npos && html.find("end_frame") != std::string::npos &&
        html.find("missing") != std::string::npos && html.find("added") != std::string::npos &&
        html.find("repeated") != std::string::npos && html.find(saved.reference.source_sha256) != std::string::npos &&
        html.find(saved.compared.source_sha256) != std::string::npos,
        "Show settings, alignment and all change ranges in HTML");

    const auto expected = case_options();
    check(saved.options.reference_channel.mode == expected.reference_channel.mode &&
        saved.options.compared_channel.mode == expected.compared_channel.mode &&
        saved.options.analysis_sample_rate == expected.analysis_sample_rate &&
        saved.options.minimum_correlation == expected.minimum_correlation &&
        saved.options.minimum_match_seconds == expected.minimum_match_seconds &&
        saved.options.minimum_change_seconds == expected.minimum_change_seconds &&
        saved.reference.decode.stream_index == 0 && saved.reference.decode.max_frames == 9 * rate &&
        saved.reference.frames_decoded == 9 * rate && saved.compared.decode.stream_index == 0 &&
        saved.compared.decode.max_frames == 500000 && saved.compared.frames_decoded != saved.reference.frames_decoded,
        "Persist both resolved streams, frame limits and all comparison settings");
    verify_edits(saved.report, 44100);
    const auto replayed = replay_case_comparison(document, folder, "edited");
    check(replayed.matches_recorded && replayed.executed_with.revision == saved.analyzer.revision &&
        replayed.executed_with.decoder_version == ffmpeg_version(), "Recompute positions on both timelines from original files");
    verify_edits(replayed.report, 44100);
    const auto empty = replay_case_comparison(document, folder, "empty");
    check(document.comparisons[1].reference.decode.max_frames == 0 && empty.matches_recorded &&
        !empty.report.initial_offset_seconds && empty.report.aligned.empty() && empty.report.changes.empty(),
        "Reopen and replay an inconclusive result with a zero-frame decode limit");
    check(replay_case_discontinuities(document, folder, "continuity").matches_recorded,
        "Retain previous analysis records in the new schema");

    auto changed = document;
    changed.comparisons[0].options.minimum_match_seconds = 60;
    const auto stricter = replay_case_comparison(changed, folder, "edited");
    check(!stricter.matches_recorded && stricter.report.aligned.empty(), "Apply saved comparison settings during replay");
    changed = document;
    ++changed.comparisons[0].report.aligned.front().reference.begin;
    check(!replay_case_comparison(changed, folder, "edited").matches_recorded, "Detect a one-frame alignment difference");
    changed = document;
    auto& changes = changed.comparisons[0].report.changes;
    const auto repetition = std::ranges::find(changes, ComparisonChangeKind::repeated, &ComparisonChange::kind);
    check(repetition != changes.end() && repetition->reference.has_value(), "Locate the repeat origin");
    --repetition->reference->end;
    check(!replay_case_comparison(changed, folder, "edited").matches_recorded, "Compare both ranges of a repeated passage");

    for (const auto& source : document.sources) {
        const auto path = folder / source.path;
        flip_first_byte(path);
        fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_comparison(document, folder, "edited")); });
        flip_first_byte(path);
    }
    std::cout << "Reopened the relocated case, replayed alignment and all edits, and rejected changes to either input\n";
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::runtime_error("Expected a command and case directory");
        const fs::path folder(argv[2]);
        if (std::string_view(argv[1]) == "--record") record_case(folder);
        else if (std::string_view(argv[1]) == "--reopen") reopen_case(folder);
        else throw std::runtime_error("Unknown comparison case command");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
