#include <cy_audio_lab/evidence.hpp>

#include "sha256.hpp"
#include "operation_control.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>

namespace cy::audio {
namespace {

struct MpegHeader {
    Mp3MpegVersion version{};
    int sample_rate{};
    int channels{};
    int bitrate_kbps{};
    std::size_t frame_size{};
    std::size_t side_information_end{};
};

bool marker(std::span<const std::uint8_t> bytes, std::size_t start, std::string_view text) {
    return start <= bytes.size() && text.size() <= bytes.size() - start
        && std::string_view(reinterpret_cast<const char*>(bytes.data() + start), text.size()) == text;
}

std::optional<MpegHeader> read_header(std::span<const std::uint8_t, 4> bytes) {
    const auto version_bits = (bytes[1] >> 3) & 3;
    const auto bitrate_index = bytes[2] >> 4;
    const auto rate_index = (bytes[2] >> 2) & 3;
    if (bytes[0] != 0xff || (bytes[1] & 0xe0) != 0xe0 || ((bytes[1] >> 1) & 3) != 1
        || version_bits == 1 || !bitrate_index || bitrate_index == 15 || rate_index == 3) return {};
    constexpr std::array<int, 3> rates{44100, 48000, 32000};
    constexpr std::array<int, 15> mpeg1_bitrates{0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
    constexpr std::array<int, 15> mpeg2_bitrates{0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
    const bool mpeg1 = version_bits == 3;
    const auto version = mpeg1 ? Mp3MpegVersion::mpeg1 : version_bits == 2 ? Mp3MpegVersion::mpeg2 : Mp3MpegVersion::mpeg25;
    const auto sample_rate = rates[rate_index] / (mpeg1 ? 1 : version_bits == 2 ? 2 : 4);
    const int channels = (bytes[3] >> 6) == 3 ? 1 : 2;
    const int bitrate = mpeg1 ? mpeg1_bitrates[bitrate_index] : mpeg2_bitrates[bitrate_index];
    const auto size = static_cast<std::size_t>((mpeg1 ? 144000 : 72000) * bitrate / sample_rate + ((bytes[2] >> 1) & 1));
    const int side = mpeg1 ? (channels == 1 ? 17 : 32) : (channels == 1 ? 9 : 17);
    const auto header_size = static_cast<std::size_t>(4 + ((bytes[1] & 1) ? 0 : 2) + side);
    if (size < header_size) return {};
    return MpegHeader{version, sample_rate, channels, bitrate, size, header_size};
}

class Mp3Input {
public:
    explicit Mp3Input(const std::filesystem::path& path) : file_(path, std::ios::binary | std::ios::ate) {
        if (!file_ || file_.tellg() < 0) throw Error(ErrorCode::io, "Cannot open MP3 file for inspection");
        size = static_cast<std::uint64_t>(file_.tellg());
    }

    void read_at(std::uint64_t offset, std::span<std::uint8_t> bytes) {
        if (offset > size || bytes.size() > size - offset) throw Error(ErrorCode::format, "MP3 data exceeds input");
        file_.seekg(static_cast<std::streamoff>(offset));
        if (!file_.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
            throw Error(ErrorCode::io, "Cannot read MP3 bytes");
        }
    }

    [[nodiscard]] std::optional<MpegHeader> header_at(std::uint64_t offset, std::uint64_t end) {
        if (offset > end || end - offset < 4) return {};
        std::array<std::uint8_t, 4> bytes{};
        read_at(offset, bytes);
        auto result = read_header(bytes);
        if (!result || result->frame_size > end - offset) return {};
        return result;
    }

    std::uint64_t size{};

private:
    std::ifstream file_;
};

bool compatible(const MpegHeader& a, const MpegHeader& b) {
    return a.version == b.version && a.sample_rate == b.sample_rate && a.channels == b.channels;
}

std::uint64_t skip_id3v2(Mp3Input& input, std::uint64_t end) {
    std::uint64_t offset = 0;
    while (end - offset >= 10) {
        detail::check_operation_cancelled();
        std::array<std::uint8_t, 10> tag{};
        input.read_at(offset, tag);
        if (!marker(tag, 0, "ID3")) break;
        if (tag[3] < 2 || tag[3] > 4) throw Error(ErrorCode::unsupported, "Unsupported ID3v2 version");
        std::uint64_t length = 0;
        for (auto byte : std::span(tag).last<4>()) {
            if (byte & 0x80) throw Error(ErrorCode::format, "Invalid ID3v2 tag size");
            length = (length << 7) | byte;
        }
        length += 10 + ((tag[3] == 4 && (tag[5] & 0x10)) ? 10 : 0);
        if (length > end - offset) throw Error(ErrorCode::format, "Truncated ID3v2 tag");
        offset += length;
    }
    return offset;
}

std::optional<std::uint64_t> find_frame(Mp3Input& input, std::uint64_t start, std::uint64_t end) {
    std::array<std::uint8_t, 16 * 1024> buffer{};
    for (auto base = start; end - base >= 4;) {
        detail::check_operation_cancelled();
        const auto size = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), end - base));
        input.read_at(base, std::span(buffer).first(size));
        for (std::size_t i = 0; i + 4 <= size; ++i) {
            const auto candidate = read_header(std::span<const std::uint8_t, 4>(buffer.data() + i, 4));
            const auto offset = base + i;
            if (!candidate || candidate->frame_size > end - offset) continue;
            const auto next_offset = offset + candidate->frame_size;
            if (next_offset == end && offset == start) return offset;
            const auto next = input.header_at(next_offset, end);
            if (!next || !compatible(*candidate, *next)) continue;
            if (offset == start) return offset;
            const auto third = input.header_at(next_offset + next->frame_size, end);
            if (third && compatible(*candidate, *third)) return offset;
        }
        base += size - 3;
    }
    return {};
}

Mp3StreamProfile read_stream_profile(const std::filesystem::path& path) {
    Mp3Input input(path);
    auto end = input.size;
    Mp3StreamProfile stream;
    if (end >= 128) {
        std::array<std::uint8_t, 3> tag{};
        input.read_at(end - 128, tag);
        stream.has_id3v1 = marker(tag, 0, "TAG");
        if (stream.has_id3v1) end -= 128;
    }
    stream.id3v2_bytes = skip_id3v2(input, end);
    const auto start = find_frame(input, stream.id3v2_bytes, end);
    if (!start) throw Error(ErrorCode::unsupported, "No recognizable MPEG Layer III stream");
    const auto first = *input.header_at(*start, end);
    stream.version = first.version;
    stream.channels = first.channels;
    stream.sample_rate = first.sample_rate;
    stream.unparsed_prefix_bytes = *start - stream.id3v2_bytes;
    detail::Sha256 digest;
    std::vector<std::uint8_t> frame;
    auto offset = *start;
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::bytes, end - *start, 128 * 1024);
    while (const auto header = input.header_at(offset, end)) {
        progress.update(offset - *start);
        if (!compatible(first, *header)) break;
        frame.resize(header->frame_size);
        input.read_at(offset, frame);
        if (offset == *start) {
            if (marker(frame, header->side_information_end, "Xing")) stream.seek_header = "Xing";
            else if (marker(frame, header->side_information_end, "Info")) stream.seek_header = "Info";
            else if (marker(frame, 36, "VBRI")) stream.seek_header = "VBRI";
            if (!stream.seek_header.empty()) {
                offset += header->frame_size;
                continue;
            }
        }
        if (!stream.audio_frames) stream.first_audio_offset = offset;
        ++stream.audio_frames;
        ++stream.bitrate_histogram_kbps[header->bitrate_kbps];
        digest.update(frame);
        offset += header->frame_size;
    }
    if (!stream.audio_frames) throw Error(ErrorCode::format, "MP3 file has no audio frames");
    stream.audio_end_offset = offset;
    stream.unparsed_suffix_bytes = end - offset;
    stream.mpeg_audio_sha256 = digest.finish();
    progress.finish(offset - *start);
    return stream;
}

bool has_unparsed_bytes(const Mp3StreamProfile& stream) {
    return stream.unparsed_prefix_bytes || stream.unparsed_suffix_bytes;
}

class WelchAverage {
public:
    void add(AudioView audio) {
        if (!batch_.sample_rate) {
            batch_.sample_rate = audio.sample_rate;
            batch_.channels = audio.channels;
            batch_.interleaved.reserve(batch_frames * static_cast<std::size_t>(audio.channels));
        }
        const auto capacity = batch_frames * static_cast<std::size_t>(batch_.channels);
        auto data = audio.interleaved;
        while (!data.empty()) {
            const auto count = std::min(capacity - batch_.interleaved.size(), data.size());
            const auto block = data.first(count);
            batch_.interleaved.insert(batch_.interleaved.end(), block.begin(), block.end());
            data = data.subspan(count);
            if (batch_.interleaved.size() == capacity) consume_batch();
        }
    }

    void finish() {
        consume_batch();
        for (double& bin : sum_) bin /= static_cast<double>(measurements_);
    }

    [[nodiscard]] double band_average(double low, double high) const {
        const auto bin = [this](double hz) {
            return std::min(sum_.size(), static_cast<std::size_t>(std::ceil(hz * fft_size / batch_.sample_rate)));
        };
        const auto start = bin(low);
        const auto end = bin(high);
        if (end <= start) return 0;
        double sum = 0;
        for (auto i = start; i < end; ++i) sum += sum_[i];
        return sum / static_cast<double>(end - start);
    }

    [[nodiscard]] std::uint64_t analyzed_frames() const noexcept { return analyzed_frames_; }

private:
    void consume_batch() {
        const auto frames = batch_.view().frame_count();
        if (frames < fft_size) return;
        const auto windows = 1 + (frames - fft_size) / hop_size;
        for (int channel = 0; channel < batch_.channels; ++channel) {
            const auto power = spectrum(batch_.view(), {fft_size, hop_size, Window::hann, SpectralScale::power_density},
                {{}, {ChannelMode::single, channel}});
            if (sum_.empty()) sum_.resize(power.bins.size());
            for (std::size_t i = 0; i < power.bins.size(); ++i) sum_[i] += power.bins[i] * static_cast<double>(windows);
            measurements_ += windows;
        }
        analyzed_frames_ += fft_size + (windows - 1) * hop_size;
        batch_.interleaved.clear();
    }

    static constexpr std::size_t batch_frames = 32768;
    static constexpr std::size_t fft_size = 2048;
    static constexpr std::size_t hop_size = 1024;
    AudioBuffer batch_;
    std::vector<double> sum_;
    std::uint64_t measurements_{};
    std::uint64_t analyzed_frames_{};
};

void measure_bandwidth(const std::filesystem::path& file, Mp3EncodingInspection& report) {
    WelchAverage spectrum;
    try {
        static_cast<void>(decode_blocks(file, [&spectrum](const AudioBlock& block) {
            spectrum.add(block.audio);
            return true;
        }));
        spectrum.finish();
    } catch (const Error& error) {
        if (error.code() == ErrorCode::cancelled) throw;
        if (error.code() == ErrorCode::io) throw;
        report.spectral_error = error.what();
        return;
    }

    report.spectral_frames = spectrum.analyzed_frames();
    const auto& stream = report.stream;
    if (report.spectral_frames < static_cast<std::uint64_t>(stream.sample_rate)) return;
    const double baseline = spectrum.band_average(1000, 4000);
    if (baseline < 1e-10) return;
    const double nyquist = stream.sample_rate / 2.0;
    for (double hz = 6500; hz + 750 < nyquist; hz += 50) {
        const double lower = spectrum.band_average(hz - 650, hz - 100);
        if (lower < baseline * 0.003) continue;
        const double upper = spectrum.band_average(hz + 100, hz + 650);
        const double tail = spectrum.band_average(hz + 100, std::min(nyquist, hz + 4000));
        const double drop = 10 * std::log10(lower / std::max(1e-22, upper));
        if (drop < 28 || tail > lower * 0.01 || drop <= report.cutoff_drop_db.value_or(0)) continue;
        report.cutoff_drop_db = drop;
        report.cutoff_hz = hz;
    }

    // The conservative check is limited to high-rate CBR MPEG-1 with a measurable edge.
    const bool high_bitrate = stream.bitrate_histogram_kbps.size() == 1
        && stream.bitrate_histogram_kbps.begin()->first >= (stream.channels == 1 ? 128 : 192);
    if (report.cutoff_hz && stream.version == Mp3MpegVersion::mpeg1 && stream.sample_rate >= 44100 && high_bitrate) {
        report.bandwidth_finding = *report.cutoff_hz <= 16500
            ? Mp3BandwidthFinding::early_cutoff : Mp3BandwidthFinding::no_early_cutoff;
    }
}

} // namespace

Mp3EncodingInspection inspect_mp3_encoding(const std::filesystem::path& file) {
    Mp3EncodingInspection report;
    report.stream = read_stream_profile(file);
    if (has_unparsed_bytes(report.stream)) {
        report.spectral_error = "Unparsed bytes outside the MP3 frame sequence";
    } else {
        measure_bandwidth(file, report);
    }
    return report;
}

Mp3EncodingComparison compare_mp3_encodings(const std::filesystem::path& reference, const std::filesystem::path& examined) {
    Mp3EncodingComparison report;
    report.reference = read_stream_profile(reference);
    report.examined = read_stream_profile(examined);
    if (has_unparsed_bytes(report.reference) || has_unparsed_bytes(report.examined)) return report;
    if (report.reference.mpeg_audio_sha256 == report.examined.mpeg_audio_sha256) {
        report.relationship = Mp3EncodingRelationship::identical_mpeg_audio;
        report.reference_coverage = report.examined_coverage = 1;
        return report;
    }
    const auto original = decode(reference);
    const auto candidate = decode(examined);
    const auto alignment = compare_recordings(original.audio.view(), candidate.audio.view());
    double original_match = 0;
    double candidate_match = 0;
    for (const auto& section : alignment.aligned) {
        original_match += static_cast<double>(section.reference.end - section.reference.begin);
        candidate_match += static_cast<double>(section.compared.end - section.compared.begin);
    }
    if (original.result.frames_decoded) report.reference_coverage = original_match / static_cast<double>(original.result.frames_decoded);
    if (candidate.result.frames_decoded) report.examined_coverage = candidate_match / static_cast<double>(candidate.result.frames_decoded);
    if (report.reference_coverage >= 0.90 && report.examined_coverage >= 0.90) {
        report.relationship = Mp3EncodingRelationship::matching_content_different_encoding;
    }
    return report;
}

} // namespace cy::audio
