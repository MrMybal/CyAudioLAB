#pragma once

#include <cy_audio_lab/export.hpp>
#include <cy_audio_lab/operation.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace cy::audio {

enum class ErrorCode { invalid_argument, io, unsupported, decode, integrity, network, format, cancelled };

#if defined(_MSC_VER)
// The C++ API uses a matching compiler and shared C++ runtime across the Windows DLL boundary.
#pragma warning(push)
#pragma warning(disable: 4275)
#endif
class CYAUDIOLAB_API Error : public std::runtime_error {
public:
    Error(ErrorCode code, const std::string& message);
    [[nodiscard]] ErrorCode code() const noexcept;

private:
    ErrorCode code_;
};
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

using Tags = std::map<std::string, std::string>;

struct AudioTrack {
    int stream_index{};
    std::string codec;
    int sample_rate{};
    int channels{};
    std::string channel_layout;
    std::optional<int> bits_per_sample;
    std::optional<std::int64_t> bit_rate;
    std::optional<double> start_seconds;
    std::optional<double> duration_seconds;
    Tags tags;
};

struct MediaInfo {
    std::string container;
    std::optional<double> duration_seconds;
    std::optional<std::int64_t> bit_rate;
    Tags tags;
    std::vector<AudioTrack> audio_tracks;
};

struct AudioView {
    std::span<const float> interleaved;
    int sample_rate{};
    int channels{};
    [[nodiscard]] std::size_t frame_count() const noexcept {
        return channels > 0 ? interleaved.size() / static_cast<std::size_t>(channels) : 0;
    }
};

struct AudioBuffer {
    std::vector<float> interleaved;
    int sample_rate{};
    int channels{};
    [[nodiscard]] AudioView view() const noexcept { return {interleaved, sample_rate, channels}; }
};

struct DecodeOptions {
    std::optional<int> stream_index;
    std::optional<std::uint64_t> max_frames;
};

struct AudioBlock {
    AudioView audio;
    std::uint64_t first_frame{};
    std::optional<double> source_timestamp_seconds;
    std::optional<double> source_timestamp_resolution_seconds; // One tick of the media time base.
};

enum class DecodeEnd { end_of_file, frame_limit, stopped };

struct DecodeResult {
    AudioTrack track;
    std::uint64_t frames_decoded{};
    DecodeEnd end{DecodeEnd::end_of_file};
};

struct DecodedAudio {
    AudioBuffer audio;
    DecodeResult result;
};

struct InputFormat {
    std::string names;
    std::string description;
    std::string extensions;
};

// The view is valid only during the callback. Return false to stop decoding.
using AudioBlockCallback = std::function<bool(const AudioBlock&)>;

[[nodiscard]] CYAUDIOLAB_API MediaInfo probe(const std::filesystem::path& file);
[[nodiscard]] CYAUDIOLAB_API DecodeResult decode_blocks(const std::filesystem::path& file,
    const AudioBlockCallback& callback, const DecodeOptions& options = {});
[[nodiscard]] CYAUDIOLAB_API DecodedAudio decode(const std::filesystem::path& file,
    const DecodeOptions& options = {});
// Starts decoding at first_frame when that position maps exactly to the file: uncompressed PCM in WAV, W64 or AIFF.
// Block frame numbers and max_frames are absolute, as with decode_blocks, and frames_decoded is the absolute end.
// Returns nothing, before calling the callback, when the stream cannot be positioned exactly: decode from the start then.
[[nodiscard]] CYAUDIOLAB_API std::optional<DecodeResult> decode_blocks_at(const std::filesystem::path& file,
    std::uint64_t first_frame, const AudioBlockCallback& callback, const DecodeOptions& options = {});
[[nodiscard]] CYAUDIOLAB_API AudioBuffer resample(AudioView audio, int target_sample_rate);
// Lists demuxers available in the linked FFmpeg, including audiovisual containers.
[[nodiscard]] CYAUDIOLAB_API std::vector<InputFormat> input_formats();
[[nodiscard]] CYAUDIOLAB_API std::string ffmpeg_version();

} // namespace cy::audio
