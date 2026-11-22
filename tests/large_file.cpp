#include <cy_audio_lab/cy_audio_lab.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {

using namespace cy::audio;
namespace fs = std::filesystem;

constexpr std::uint32_t sample_rate = 16000;
constexpr std::uint32_t data_bytes = 256 * 1024 * 1024;
constexpr std::uint64_t frame_count = data_bytes / 4;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void write_le(std::ofstream& output, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) output.put(static_cast<char>(value >> (8 * i)));
}

void generate_wave(const fs::path& path) {
    std::ofstream output(path, std::ios::binary);
    output.write("RIFF", 4);
    write_le(output, data_bytes + 36, 4);
    output.write("WAVEfmt ", 8);
    write_le(output, 16, 4);
    write_le(output, 1, 2);
    write_le(output, 2, 2);
    write_le(output, sample_rate, 4);
    write_le(output, sample_rate * 4, 4);
    write_le(output, 4, 2);
    write_le(output, 16, 2);
    output.write("data", 4);
    write_le(output, data_bytes, 4);
    std::array<char, 65536> block{};
    for (std::size_t i = 0; i < block.size(); i += 4) {
        block[i + 1] = 0x20; // +8192
        block[i + 3] = static_cast<char>(0xc0); // -16384
    }
    for (std::uint32_t i = 0; i < data_bytes; i += static_cast<std::uint32_t>(block.size())) {
        output.write(block.data(), static_cast<std::streamsize>(block.size()));
    }
    output.close();
    require(static_cast<bool>(output), "Cannot write large WAV fixture");
}

void expect_cancelled(const OperationControl& control, auto&& function) {
    try {
        with_operation_control(control, function);
    } catch (const Error& error) {
        if (error.code() == ErrorCode::cancelled) return;
        throw;
    }
    throw std::runtime_error("Expected ErrorCode::cancelled");
}

void check_large_file(const fs::path& directory) {
    fs::create_directories(directory);
    const auto path = directory / "large.wav";
    struct Fixture {
        fs::path path;
        ~Fixture() { std::error_code error; fs::remove(path, error); }
    } fixture{path};
    generate_wave(path);

    std::uint64_t hashed{};
    const auto source = with_operation_control({{}, [&](const OperationProgress& event) {
        require(event.stage == OperationStage::hashing && event.unit == OperationUnit::bytes, "Unexpected hash progress stage");
        require(event.completed >= hashed && event.total == data_bytes + 44, "Invalid hash progress");
        hashed = event.completed;
    }}, [&] { return register_source(path); });
    require(hashed == data_bytes + 44 && source.byte_size == hashed && source.sha256.size() == 64, "Wrong source size or hash");

    std::uint64_t next_frame{};
    std::size_t max_block{};
    std::uint64_t decoded{};
    bool observed_unknown_total = false;
    const auto result = with_operation_control({{}, [&](const OperationProgress& event) {
        require(event.stage == OperationStage::decoding && event.unit == OperationUnit::frames, "Unexpected decode progress stage");
        require(event.completed >= decoded && event.completed <= next_frame, "Invalid decode progress");
        observed_unknown_total |= !event.total;
        if (event.total) require(event.total == frame_count, "Wrong final decode total");
        decoded = event.completed;
    }}, [&] {
        return decode_blocks(path, [&](const AudioBlock& block) {
            const auto frames = block.audio.frame_count();
            require(block.first_frame == next_frame && frames > 0, "Noncontiguous decode");
            require(block.audio.sample_rate == sample_rate && block.audio.channels == 2, "Wrong decoded format");
            require(block.audio.interleaved.front() == 0.25F && block.audio.interleaved.back() == -0.5F, "Wrong PCM samples");
            max_block = std::max(max_block, frames);
            next_frame += frames;
            return true;
        });
    });
    require(result.end == DecodeEnd::end_of_file && result.frames_decoded == frame_count && decoded == frame_count, "Incomplete decode");
    require(observed_unknown_total && max_block <= 32768, "Decode block size or progress contract changed");

    std::stop_source hash_stop;
    bool hashing_started = false;
    expect_cancelled({hash_stop.get_token(), [&](const OperationProgress& event) {
        if (event.stage == OperationStage::hashing && event.completed >= 4 * 1024 * 1024) {
            hashing_started = true;
            hash_stop.request_stop();
        }
    }}, [&] { static_cast<void>(sha256(path)); });
    require(hashing_started, "Hash cancellation did not interrupt active work");
    bool entered = false;
    expect_cancelled({hash_stop.get_token(), {}}, [&] { entered = true; });
    require(!entered, "A pre-cancelled request entered the operation");

    std::stop_source decode_stop;
    std::uint64_t frames_before_cancel{};
    expect_cancelled({decode_stop.get_token(), {}}, [&] {
        static_cast<void>(decode_blocks(path, [&](const AudioBlock& block) {
            frames_before_cancel += block.audio.frame_count();
            if (frames_before_cancel >= 8192) {
                const std::jthread cancel([&] { decode_stop.request_stop(); });
            }
            return true;
        }));
    });
    require(frames_before_cancel >= 8192 && frames_before_cancel < frame_count, "Decode did not stop partway");
    require(decode_blocks(path, [](const AudioBlock&) { return false; }).end == DecodeEnd::stopped, "Block callback stop changed");

    const auto audio = decode(path, {.max_frames = 65536}).audio;
    std::stop_source fft_stop;
    bool analyzed_windows = false;
    expect_cancelled({fft_stop.get_token(), [&](const OperationProgress& event) {
        if (event.stage == OperationStage::analyzing && event.unit == OperationUnit::windows && event.completed == 32) {
            require(event.total && *event.total > event.completed, "FFT already complete");
            analyzed_windows = true;
            fft_stop.request_stop();
        }
    }}, [&] { static_cast<void>(spectrum(audio.view(), {.window_size = 512, .hop_size = 256})); });
    require(analyzed_windows, "FFT cancellation did not interrupt active work");

    CaseDocument document;
    document.sources.push_back(source);
    document.sources.back().path = path.filename();
    const auto& saved = document.sources.back();
    require(!saved.media.audio_tracks.empty(), "Source has no audio");
    const auto stream = saved.media.audio_tracks.front().stream_index;
    const auto record = record_case_channel_stats(document, directory, saved.sha256, stream,
        {frame_count - 4096, frame_count}, "tail");
    require(record.channels.size() == 2 && record.channels[0].rms == 0.25 && record.channels[1].rms == 0.5, "Wrong late-range stats");
    document.channel_stats.push_back(record);
    const auto manifest = directory / "case.json";
    save_case(manifest, document);
    const auto manifest_digest = sha256(manifest);
    std::stop_source save_stop;
    auto changed_document = document;
    changed_document.channel_stats.clear();
    expect_cancelled({save_stop.get_token(), [&](const OperationProgress& event) {
        if (event.stage == OperationStage::writing_case && event.completed != 0) save_stop.request_stop();
    }}, [&] { save_case(manifest, changed_document); });
    require(sha256(manifest) == manifest_digest, "Cancelled save changed the existing case");

    std::stop_source replay_stop;
    bool verification_complete = false;
    expect_cancelled({replay_stop.get_token(), [&](const OperationProgress& event) {
        if (event.stage == OperationStage::verifying_files && event.completed == 1 && event.total == 1) verification_complete = true;
        if (event.stage == OperationStage::replaying_analyses && event.completed == 0) replay_stop.request_stop();
    }}, [&] { static_cast<void>(replay_case(manifest)); });
    require(verification_complete, "Reopened case did not verify its source before cancellation");

    std::stop_source replay_hash_stop;
    expect_cancelled({replay_hash_stop.get_token(), [&](const OperationProgress& event) {
        if (event.stage == OperationStage::hashing && event.completed != 0) replay_hash_stop.request_stop();
    }}, [&] { static_cast<void>(replay_case(manifest)); });

    const auto replay = replay_case(manifest);
    require(replay.matches_recorded && replay.files.size() == 1 && replay.analyses.size() == 1, "Reopened case did not match");
    fs::remove(manifest);
    std::cout << "Validated " << frame_count << " frames, maximum block " << max_block << " frames\n";
}

} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 2, "Expected test output directory");
        check_large_file(argv[1]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
