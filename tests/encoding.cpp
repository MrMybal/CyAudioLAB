#include <cy_audio_lab/evidence.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>

using namespace cy::audio;

namespace {

namespace fs = std::filesystem;

constexpr auto time_reference = std::uint64_t{8589934677};
constexpr std::string_view coding_history = "A=PCM,F=48000,W=16,M=stereo,T=CyAudioLab\r\n";
constexpr std::uint32_t sample_rate = 48000;
constexpr std::uint32_t source_frames = 10 * sample_rate;

void check(bool result, const char* message) {
    if (!result) throw std::runtime_error(message);
}

template<class Function>
void fails_with(ErrorCode code, const Function& function) {
    try {
        function();
    } catch (const Error& error) {
        if (error.code() == code) return;
        throw;
    }
    throw std::runtime_error("Expected encoding inspection to fail");
}

void write_le(std::ostream& output, std::uint64_t value, unsigned int length) {
    for (unsigned int i = 0; i < length; ++i) output.put(static_cast<char>((value >> (8 * i)) & 255));
}

void make_bwf(const std::filesystem::path& file) {
    std::array<char, 602> bext{};
    const auto field = [&](std::size_t offset, std::string_view value) {
        std::ranges::copy(value, bext.begin() + static_cast<std::ptrdiff_t>(offset));
    };
    const auto number = [&](std::size_t offset, std::uint64_t value, unsigned int length) {
        for (unsigned int i = 0; i < length; ++i) bext[offset + i] = static_cast<char>((value >> (8 * i)) & 255);
    };
    field(0, "Controlled BWF source");
    field(256, "CyAudioLab");
    field(288, "RECORDING-0001");
    field(320, "2026-11-22");
    field(330, "08:09:10");
    number(338, time_reference, 8);
    number(346, 2, 2);
    number(348, 0x342b0a06, 4);
    number(412, static_cast<std::uint16_t>(-2300), 2);
    number(414, 450, 2);
    number(416, static_cast<std::uint16_t>(-125), 2);
    number(418, 0x7fff, 2);
    number(420, static_cast<std::uint16_t>(-1800), 2);

    const auto data_bytes = source_frames * 4;
    const auto bext_bytes = bext.size() + coding_history.size();
    std::ofstream output(file, std::ios::binary);
    output << "RIFF";
    write_le(output, 36 + data_bytes + 8 + bext_bytes + (bext_bytes & 1), 4);
    output << "WAVEfmt ";
    write_le(output, 16, 4);
    write_le(output, 1, 2);
    write_le(output, 2, 2);
    write_le(output, sample_rate, 4);
    write_le(output, sample_rate * 4, 4);
    write_le(output, 4, 2);
    write_le(output, 16, 2);
    output << "bext";
    write_le(output, bext_bytes, 4);
    output.write(bext.data(), static_cast<std::streamsize>(bext.size()));
    output << coding_history;
    if (bext_bytes & 1) output.put('\0');
    output << "data";
    write_le(output, data_bytes, 4);

    std::mt19937 random(28193);
    for (std::uint32_t i = 0; i < source_frames; ++i) {
        const double time = static_cast<double>(i) / sample_rate;
        const double level = 0.6 + 0.16 * std::sin(4 * time) + 0.12 * std::sin(95 * time);
        const auto noise = [&](double amplitude) {
            return (static_cast<double>(random()) / std::mt19937::max() - 0.5) * amplitude;
        };
        const auto shared = (noise(18000) + 1200 * std::sin((1000 + 30 * time) * time)) * level;
        write_le(output, static_cast<std::uint16_t>(static_cast<int>(shared + noise(2000))), 2);
        write_le(output, static_cast<std::uint16_t>(static_cast<int>(shared + noise(2200))), 2);
    }
    output.close();
    check(static_cast<bool>(output), "Cannot write BWF fixture");
}

void verify_bext(const BwfMetadata& bext) {
    check(bext.chunk.id == "bext" && bext.chunk.data_offset == 44 && bext.chunk.size == 602 + coding_history.size(), "BWF chunk byte range is incorrect");
    check(bext.version == 2 && bext.description == "Controlled BWF source" && bext.originator == "CyAudioLab"
        && bext.originator_reference == "RECORDING-0001", "Read BWF origin fields");
    check(bext.origination_date == "2026-11-22" && bext.origination_time == "08:09:10"
        && bext.time_reference_samples == time_reference, "Read the 64-bit sample time reference");
    check(bext.umid && bext.umid->front() == 6 && (*bext.umid)[3] == 0x34 && !bext.reserved_bytes_nonzero, "Read binary UMID");
    check(bext.loudness && bext.loudness->integrated_lufs == -23 && bext.loudness->range_lu == 4.5
        && bext.loudness->max_true_peak_dbtp == -1.25 && !bext.loudness->max_momentary_lufs
        && bext.loudness->max_short_term_lufs == -18, "Read signed loudness fields and unset sentinel");
    check(bext.coding_history == coding_history, "BWF coding history lost its line ending or includes padding");
}

void verify_bwf(const std::filesystem::path& folder) {
    const auto classic = folder / "bwf-v2.wav";
    const auto filestruct = inspect_wave(classic);
    const auto read = inspect_bwf(classic);
    check(filestruct.container == WaveContainer::riff && filestruct.trailing_bytes == 0 && read.size() == 1, "Read BWF RIFF structure");
    verify_bext(read.front());
    const auto rf64 = folder / "bwf-rf64.wav";
    const auto rf64_structure = inspect_wave(rf64);
    const auto rf64_bext = inspect_bwf(rf64);
    const auto data = std::ranges::find(rf64_structure.chunks, "data", &RiffChunk::id);
    check(rf64_structure.container == WaveContainer::rf64 && rf64_structure.trailing_bytes == 0
        && data != rf64_structure.chunks.end() && data->size == source_frames * 4, "Resolve RF64 data size from ds64");
    check(rf64_bext.size() == 1 && rf64_bext.front().originator == "CyAudioLab-RF64"
        && rf64_bext.front().time_reference_samples == time_reference, "Read FFmpeg-generated RF64 bext");
    std::cout << "RIFF BWF v2 and RF64 BWF: time reference " << time_reference << '\n';
}

Mp3EncodingInspection examine(const std::filesystem::path& file, int bitrate) {
    auto report = inspect_mp3_encoding(file);
    const auto& stream = report.stream;
    check(stream.version == Mp3MpegVersion::mpeg1 && stream.sample_rate == sample_rate && stream.channels == 2 && stream.audio_frames > 400
        && stream.bitrate_histogram_kbps.size() == 1 && stream.bitrate_histogram_kbps.contains(bitrate), "Read native MPEG headers");
    check(stream.first_audio_offset >= stream.id3v2_bytes && stream.audio_end_offset > stream.first_audio_offset
        && stream.audio_end_offset <= std::filesystem::file_size(file) && stream.unparsed_suffix_bytes == 0
        && stream.mpeg_audio_sha256.size() == 64, "Read MP3 byte ranges and frame digest");
    check(!report.spectral_error && report.spectral_frames > 9 * sample_rate, "Analyze decoded MP3 bandwidth");
    std::cout << file.filename().string() << " / " << bitrate << " kbps / " << stream.audio_frames << " frames / cutoff "
        << report.cutoff_hz.value_or(0) << " Hz / drop " << report.cutoff_drop_db.value_or(0) << " dB / finding "
        << static_cast<int>(report.bandwidth_finding) << '\n';
    return report;
}

void verify_mp3(const std::filesystem::path& folder) {
    const auto before_file = folder / "before.mp3";
    const auto after_file = folder / "after.mp3";
    const auto before = examine(before_file, 96);
    const auto after = examine(after_file, 192);
    const auto direct = examine(folder / "direct.mp3", 192);
    const auto filtered_once = examine(folder / "filtered-once.mp3", 192);
    check(before.cutoff_hz && after.cutoff_hz && direct.cutoff_hz, "Missing the three MP3 bandwidth edges");
    check(std::abs(*before.cutoff_hz - *after.cutoff_hz) < 700 && *after.cutoff_hz + 2000 < *direct.cutoff_hz,
        "Prior MP3 cutoff should survive the higher-rate encode");
    check(after.bandwidth_finding == Mp3BandwidthFinding::early_cutoff && direct.bandwidth_finding == Mp3BandwidthFinding::no_early_cutoff,
        "The direct and double-encoded outputs should have different findings");
    check(filtered_once.bandwidth_finding == Mp3BandwidthFinding::early_cutoff,
        "An explicit low-pass in a single encode can produce the same bandwidth indication");

    const auto relationship = compare_mp3_encodings(before_file, after_file);
    std::cout << "96 -> 192 matched PCM coverage " << relationship.reference_coverage << " / " << relationship.examined_coverage << '\n';
    check(relationship.relationship == Mp3EncodingRelationship::matching_content_different_encoding
        && relationship.reference.mpeg_audio_sha256 != relationship.examined.mpeg_audio_sha256, "Compare actual MPEG encodings");
    const auto same_rate = compare_mp3_encodings(before_file, folder / "same-rate.mp3");
    std::cout << "96 -> 96 matched PCM coverage " << same_rate.reference_coverage << " / " << same_rate.examined_coverage << '\n';
    check(same_rate.relationship == Mp3EncodingRelationship::matching_content_different_encoding, "Detect different encodings at equal bitrate with a reference");
    const auto retagged = compare_mp3_encodings(before_file, folder / "retagged.mp3");
    check(sha256(before_file) != sha256(folder / "retagged.mp3") && retagged.relationship == Mp3EncodingRelationship::identical_mpeg_audio,
        "An ID3 metadata change must preserve the audio frames' identity");

    const auto with_suffix = folder / "unparsed-tail.mp3";
    std::filesystem::copy_file(before_file, with_suffix, std::filesystem::copy_options::overwrite_existing);
    std::ofstream(with_suffix, std::ios::binary | std::ios::app) << "Unparsed tail";
    const auto partial = inspect_mp3_encoding(with_suffix);
    check(partial.stream.unparsed_suffix_bytes == 13 && partial.stream.mpeg_audio_sha256 == before.stream.mpeg_audio_sha256
        && partial.bandwidth_finding == Mp3BandwidthFinding::inconclusive && partial.spectral_error,
        "Report the verified frame prefix without assuming that unknown bytes are metadata");
    check(compare_mp3_encodings(before_file, with_suffix).relationship == Mp3EncodingRelationship::inconclusive,
        "An incomplete frame scan must not imply whole-stream equality");
}

void record_case(const fs::path& folder) {
    const auto legacy = folder / "bwf-legacy.wav";
    fs::copy_file(folder / "bwf-v2.wav", legacy);
    std::fstream bytes(legacy, std::ios::binary | std::ios::in | std::ios::out);
    bytes.seekp(44).put(static_cast<char>(0xe9));
    bytes.close();
    check(static_cast<bool>(bytes), "Write a legacy byte in the BWF description");

    CaseDocument document;
    document.title = "Container and encoding replay";
    for (const auto* name : {"bwf-v2.wav", "bwf-rf64.wav", "bwf-legacy.wav", "before.mp3", "after.mp3",
             "direct.mp3", "unparsed-tail.mp3", "retagged.mp3"}) {
        auto source = register_source(folder / name);
        source.path = name;
        document.sources.push_back(std::move(source));
    }
    for (std::size_t i = 0; i < 3; ++i) {
        const auto& source = document.sources[i];
        document.encoding_inspections.push_back(record_case_wave_inspection(
            document, folder, source.sha256, source.path.string()));
    }
    for (std::size_t i = 3; i < 7; ++i) {
        const auto& source = document.sources[i];
        document.encoding_inspections.push_back(record_case_mp3_inspection(
            document, folder, source.sha256, source.path.string()));
    }
    document.encoding_inspections.push_back(record_case_mp3_comparison(
        document, folder, document.sources[3].sha256, document.sources[4].sha256, "reencoded"));
    document.encoding_inspections.push_back(record_case_mp3_comparison(
        document, folder, document.sources[3].sha256, document.sources[7].sha256, "retagged"));
    save_case(folder / "case.json", document);
}

void flip_first_byte(const fs::path& path) {
    std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
    const auto byte = file.get();
    check(byte != std::char_traits<char>::eof(), "Read fixture byte for integrity check");
    file.seekp(0).put(static_cast<char>(byte ^ 1));
    file.close();
    check(static_cast<bool>(file), "Modify the fixture without changing its size");
}

void reopen_case(const fs::path& folder) {
    const auto document = load_case(folder / "case.json");
    const auto& records = document.encoding_inspections;
    check(records.size() == 9, "Restore all saved encoding inspection variants");
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 7") != std::string::npos && json.find("bytes_hex") != std::string::npos &&
        serialize_case(parse_case(json)) == json, "Round-trip schema v7, including legacy BWF bytes");
    const auto html = render_html_report(document);
    check(html.find("Container and encoding inspection") != std::string::npos &&
        html.find("time_reference_samples") != std::string::npos && html.find("8589934677") != std::string::npos &&
        html.find("coding_history") != std::string::npos && html.find("mpeg_audio_sha256") != std::string::npos &&
        html.find("cutoff_drop_db") != std::string::npos && html.find("matching_content_different_encoding") != std::string::npos,
        "Expose BWF fields, MPEG frame evidence and re-encoding indicators in HTML");

    const auto& classic = std::get<WaveContainerInspection>(records[0].report);
    check(classic.structure.container == WaveContainer::riff && classic.bext.size() == 1, "Restore RIFF BWF");
    verify_bext(classic.bext.front());
    const auto& rf64 = std::get<WaveContainerInspection>(records[1].report);
    check(rf64.structure.container == WaveContainer::rf64 && rf64.bext.size() == 1 &&
        rf64.bext.front().originator == "CyAudioLab-RF64", "Restore RF64 container and BWF metadata");
    const auto& legacy = std::get<WaveContainerInspection>(records[2].report);
    check(legacy.bext.size() == 1 && legacy.bext.front().description ==
        std::string(1, static_cast<char>(0xe9)) + "ontrolled BWF source", "Restore the exact bytes of the legacy description");

    const auto& before = std::get<Mp3EncodingInspection>(records[3].report);
    const auto& after = std::get<Mp3EncodingInspection>(records[4].report);
    const auto& direct = std::get<Mp3EncodingInspection>(records[5].report);
    const auto& partial = std::get<Mp3EncodingInspection>(records[6].report);
    check(before.stream.bitrate_histogram_kbps.contains(96) && after.stream.bitrate_histogram_kbps.contains(192) &&
        before.cutoff_hz && after.cutoff_hz && after.cutoff_drop_db && after.bandwidth_finding == Mp3BandwidthFinding::early_cutoff &&
        direct.bandwidth_finding == Mp3BandwidthFinding::no_early_cutoff && partial.stream.unparsed_suffix_bytes == 13 &&
        partial.spectral_error && !partial.cutoff_hz, "Restore bandwidth indicators, bitrates and inconclusive diagnostics");
    const auto& reencoded = std::get<Mp3EncodingComparison>(records[7].report);
    const auto& retagged = std::get<Mp3EncodingComparison>(records[8].report);
    check(records[7].reference_sha256 == document.sources[3].sha256 && records[7].source_sha256 == document.sources[4].sha256 &&
        reencoded.relationship == Mp3EncodingRelationship::matching_content_different_encoding &&
        reencoded.reference == before.stream && reencoded.examined == after.stream && reencoded.reference_coverage >= 0.9 &&
        reencoded.examined_coverage >= 0.9 && retagged.relationship == Mp3EncodingRelationship::identical_mpeg_audio,
        "Restore the MP3 comparison and distinguish altered MPEG bytes from retagging");
    for (const auto& record : records) {
        const auto replay = replay_case_encoding_inspection(document, folder, record.id);
        check(replay.matches_recorded && replay.executed_with.revision == record.analyzer.revision &&
            replay.executed_with.decoder_version == ffmpeg_version(), "Recompute the encoding evidence from a relocated source");
    }

    auto changed = document;
    ++std::get<WaveContainerInspection>(changed.encoding_inspections[0].report).bext.front().time_reference_samples;
    check(!replay_case_encoding_inspection(changed, folder, "bwf-v2.wav").matches_recorded, "Detect a mismatch in BWF metadata");
    changed = document;
    *std::get<Mp3EncodingInspection>(changed.encoding_inspections[4].report).cutoff_hz += 100;
    check(!replay_case_encoding_inspection(changed, folder, "after.mp3").matches_recorded, "Detect a mismatch in MP3 bandwidth");
    for (const auto i : {3, 4}) {
        const auto file = folder / document.sources[i].path;
        flip_first_byte(file);
        fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_encoding_inspection(document, folder, "reencoded")); });
        flip_first_byte(file);
    }
    std::cout << "Reopened the relocated case and replayed BWF and MP3 evidence. Changes to either MP3 were rejected.\n";
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::runtime_error("Expected a command and fixture directory");
        const std::filesystem::path folder(argv[2]);
        if (std::string_view(argv[1]) == "--prepare") make_bwf(folder / "bwf-v2.wav");
        else if (std::string_view(argv[1]) == "--check") {
            verify_bwf(folder);
            verify_mp3(folder);
        } else if (std::string_view(argv[1]) == "--record-case") record_case(folder);
        else if (std::string_view(argv[1]) == "--reopen-case") reopen_case(folder);
        else throw std::runtime_error("Unknown encoding test command");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
