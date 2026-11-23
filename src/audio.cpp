#include <cy_audio_lab/audio.hpp>

#include "operation_control.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <cerrno>
#include <fstream>
#include <limits>
#include <memory>
#include <type_traits>

namespace cy::audio {
namespace {

void check_av(int status, ErrorCode code, const std::string& operation) {
    if (status < 0) {
        detail::check_operation_cancelled();
        char message[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(status, message, sizeof(message));
        throw Error(code, operation + ": " + message);
    }
}

struct InputIo {
    std::ifstream file;
    std::int64_t size{};
};

int read_input(void* opaque, std::uint8_t* data, int bytes) {
    if (detail::operation_stop_requested()) return AVERROR_EXIT;
    auto& file = static_cast<InputIo*>(opaque)->file;
    file.read(reinterpret_cast<char*>(data), bytes);
    if (file.bad()) return AVERROR(EIO);
    return file.gcount() ? static_cast<int>(file.gcount()) : AVERROR_EOF;
}

std::int64_t seek_input(void* opaque, std::int64_t offset, int whence) {
    if (detail::operation_stop_requested()) return AVERROR_EXIT;
    auto& input = *static_cast<InputIo*>(opaque);
    auto& file = input.file;
    whence &= ~AVSEEK_FORCE;
    if (whence == AVSEEK_SIZE) return input.size;
    file.clear();
    if (whence == SEEK_SET) file.seekg(offset, std::ios::beg);
    else if (whence == SEEK_CUR) file.seekg(offset, std::ios::cur);
    else if (whence == SEEK_END) file.seekg(offset, std::ios::end);
    else return AVERROR(EINVAL);
    return file ? static_cast<std::int64_t>(file.tellg()) : AVERROR(EIO);
}

int reject_external_input(AVFormatContext*, AVIOContext**, const char*, int, AVDictionary**) {
    return AVERROR(EACCES);
}

struct Input {
    InputIo io;
    AVIOContext* avio{};
    AVFormatContext* format{};

    explicit Input(const std::filesystem::path& path) {
        detail::check_operation_cancelled();
        io.file.open(path, std::ios::binary | std::ios::ate);
        if (!io.file || io.file.tellg() < 0) throw Error(ErrorCode::io, "Cannot open input file");
        io.size = static_cast<std::int64_t>(io.file.tellg());
        io.file.seekg(0);
        auto name = path.filename().u8string();
        constexpr int buffer_size = 64 * 1024;
        auto* buffer = static_cast<std::uint8_t*>(av_malloc(buffer_size));
        if (!buffer) throw std::bad_alloc();
        avio = avio_alloc_context(buffer, buffer_size, 0, &io, read_input, nullptr, seek_input);
        if (!avio) {
            av_free(buffer);
            throw std::bad_alloc();
        }
        try {
            format = avformat_alloc_context();
            if (!format) throw std::bad_alloc();
            format->pb = avio;
            format->flags |= AVFMT_FLAG_CUSTOM_IO;
            format->interrupt_callback = {[](void*) -> int { return detail::operation_stop_requested(); }, nullptr};
            format->io_open = reject_external_input;
            check_av(avformat_open_input(&format, reinterpret_cast<const char*>(name.c_str()),
                nullptr, nullptr), ErrorCode::format, "Recognize audio container");
            check_av(avformat_find_stream_info(format, nullptr), ErrorCode::format, "Probe streams");
            detail::check_operation_cancelled();
        } catch (...) {
            close();
            throw;
        }
    }

    ~Input() { close(); }
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;

private:
    void close() noexcept {
        avformat_close_input(&format);
        av_freep(&avio->buffer);
        avio_context_free(&avio);
    }
};

std::optional<double> seconds(std::int64_t ticks, AVRational base) {
    return ticks == AV_NOPTS_VALUE || base.den == 0 ? std::nullopt
        : std::optional{static_cast<double>(ticks) * av_q2d(base)};
}

Tags read_tags(const AVDictionary* dict) {
    Tags tags;
    const AVDictionaryEntry* entry = nullptr;
    while ((entry = av_dict_get(dict, "", entry, AV_DICT_IGNORE_SUFFIX))) {
        tags.insert_or_assign(entry->key, entry->value);
    }
    return tags;
}

AudioTrack describe(const AVStream& stream) {
    const auto& codec = *stream.codecpar;
    AudioTrack track;
    track.stream_index = stream.index;
    track.codec = avcodec_get_name(codec.codec_id);
    track.sample_rate = codec.sample_rate;
    track.channels = codec.ch_layout.nb_channels;
    char layout[128]{};
    if (av_channel_layout_describe(&codec.ch_layout, layout, sizeof(layout)) >= 0) {
        track.channel_layout = layout;
    }
    const int bits = codec.bits_per_raw_sample > 0 ? codec.bits_per_raw_sample
        : av_get_exact_bits_per_sample(codec.codec_id);
    if (bits > 0) track.bits_per_sample = bits;
    if (codec.bit_rate > 0) track.bit_rate = codec.bit_rate;
    track.start_seconds = seconds(stream.start_time, stream.time_base);
    track.duration_seconds = seconds(stream.duration, stream.time_base);
    track.tags = read_tags(stream.metadata);
    return track;
}

template<typename T>
float sample_at(const std::uint8_t* data, std::size_t index) {
    const T value = reinterpret_cast<const T*>(data)[index];
    if constexpr (std::is_same_v<T, std::uint8_t>) return (static_cast<float>(value) - 128) / 128;
    else if constexpr (std::is_integral_v<T>) return static_cast<float>(
        static_cast<double>(value) / -static_cast<double>(std::numeric_limits<T>::min()));
    else return static_cast<float>(value);
}

void interleave(const AVFrame& frame, std::size_t count, std::vector<float>& output) {
    const auto format = static_cast<AVSampleFormat>(frame.format);
    const bool planar = av_sample_fmt_is_planar(format) != 0;
    const auto channels = static_cast<std::size_t>(frame.ch_layout.nb_channels);
    using Reader = float (*)(const std::uint8_t*, std::size_t);
    Reader read = nullptr;
    switch (av_get_packed_sample_fmt(format)) {
    case AV_SAMPLE_FMT_U8: read = sample_at<std::uint8_t>; break;
    case AV_SAMPLE_FMT_S16: read = sample_at<std::int16_t>; break;
    case AV_SAMPLE_FMT_S32: read = sample_at<std::int32_t>; break;
    case AV_SAMPLE_FMT_S64: read = sample_at<std::int64_t>; break;
    case AV_SAMPLE_FMT_FLT: read = sample_at<float>; break;
    case AV_SAMPLE_FMT_DBL: read = sample_at<double>; break;
    default: throw Error(ErrorCode::unsupported, "Unsupported decoded sample format");
    }
    if (count > output.max_size() / channels) throw Error(ErrorCode::decode, "Audio block too large");
    output.resize(count * channels);
    for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t c = 0; c < channels; ++c) {
            const auto index = i * channels + c;
            output[index] = planar ? read(frame.extended_data[c], i)
                : read(frame.extended_data[0], index);
        }
    }
}

template<typename T, void (*Free)(T**)>
struct AvDeleter {
    void operator()(T* pointer) const noexcept { Free(&pointer); }
};

} // namespace

Error::Error(ErrorCode code, const std::string& message) : std::runtime_error(message), code_(code) {}
ErrorCode Error::code() const noexcept { return code_; }

MediaInfo probe(const std::filesystem::path& file) {
    const Input input(file);
    const auto& format = *input.format;
    MediaInfo info;
    info.container = format.iformat->name;
    info.duration_seconds = seconds(format.duration, AVRational{1, AV_TIME_BASE});
    if (format.bit_rate > 0) info.bit_rate = format.bit_rate;
    info.tags = read_tags(format.metadata);
    for (unsigned int index = 0; index < format.nb_streams; ++index) {
        const auto& stream = *format.streams[index];
        if (stream.codecpar->codec_type == AVMEDIA_TYPE_AUDIO) info.audio_tracks.push_back(describe(stream));
    }
    return info;
}

DecodeResult decode_blocks(const std::filesystem::path& file, const AudioBlockCallback& callback,
    const DecodeOptions& options) {
    if (!callback || (options.stream_index && *options.stream_index < 0)) {
        throw Error(ErrorCode::invalid_argument, "Invalid audio decode options");
    }
    detail::OperationCounter progress(OperationStage::decoding, OperationUnit::frames, options.max_frames, 4096);
    const Input input(file);
    auto* format = input.format;
    const int index = options.stream_index ? *options.stream_index
        : av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (index < 0 || static_cast<unsigned int>(index) >= format->nb_streams
        || format->streams[index]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) {
        throw Error(ErrorCode::unsupported, "Requested audio stream is unavailable");
    }
    const auto& stream = *format->streams[index];
    const auto* decoder = avcodec_find_decoder(stream.codecpar->codec_id);
    if (!decoder) throw Error(ErrorCode::unsupported, "Decoder unavailable for selected audio stream");
    std::unique_ptr<AVCodecContext, AvDeleter<AVCodecContext, avcodec_free_context>> codec(
        avcodec_alloc_context3(decoder));
    std::unique_ptr<AVPacket, AvDeleter<AVPacket, av_packet_free>> packet(av_packet_alloc());
    std::unique_ptr<AVFrame, AvDeleter<AVFrame, av_frame_free>> frame(av_frame_alloc());
    if (!codec || !packet || !frame) throw std::bad_alloc();
    check_av(avcodec_parameters_to_context(codec.get(), stream.codecpar), ErrorCode::decode, "Set decoder parameters");
    codec->pkt_timebase = stream.time_base;
    check_av(avcodec_open2(codec.get(), decoder, nullptr), ErrorCode::decode, "Open audio decoder");

    DecodeResult result{describe(stream)};
    const auto finish = [&] {
        progress.finish(result.frames_decoded);
        return std::move(result);
    };
    if (options.max_frames == 0) {
        result.end = DecodeEnd::frame_limit;
        return finish();
    }
    std::vector<float> samples;
    auto receive_frames = [&] {
        for (;;) {
            detail::check_operation_cancelled();
            const int status = avcodec_receive_frame(codec.get(), frame.get());
            if (status == AVERROR(EAGAIN) || status == AVERROR_EOF) return true;
            check_av(status, ErrorCode::decode, "Decode audio frame");
            if (frame->sample_rate <= 0 || frame->ch_layout.nb_channels <= 0 || frame->nb_samples < 0) {
                throw Error(ErrorCode::decode, "Invalid decoded audio frame");
            }
            if (!result.frames_decoded) {
                result.track.sample_rate = frame->sample_rate;
                result.track.channels = frame->ch_layout.nb_channels;
                char layout[128]{};
                if (av_channel_layout_describe(&frame->ch_layout, layout, sizeof(layout)) >= 0) {
                    result.track.channel_layout = layout;
                }
            }
            if (frame->sample_rate != result.track.sample_rate || frame->ch_layout.nb_channels != result.track.channels) {
                throw Error(ErrorCode::unsupported, "Audio stream changes sample rate or channel count");
            }
            const auto count = static_cast<std::uint64_t>(frame->nb_samples);
            const auto keep = options.max_frames ? std::min(count, *options.max_frames - result.frames_decoded) : count;
            if (keep) {
                interleave(*frame, static_cast<std::size_t>(keep), samples);
                const auto timestamp = seconds(frame->best_effort_timestamp, stream.time_base);
                const AudioBlock block{{samples, result.track.sample_rate, result.track.channels},
                    result.frames_decoded, timestamp, timestamp ? seconds(1, stream.time_base) : std::nullopt};
                result.frames_decoded += keep;
                const bool keep_decoding = callback(block);
                progress.update(result.frames_decoded);
                if (!keep_decoding) {
                    result.end = DecodeEnd::stopped;
                    return false;
                }
            }
            av_frame_unref(frame.get());
            if (options.max_frames == result.frames_decoded) {
                result.end = DecodeEnd::frame_limit;
                return false;
            }
        }
    };

    for (;;) {
        detail::check_operation_cancelled();
        const int status = av_read_frame(format, packet.get());
        if (status == AVERROR_EOF) break;
        check_av(status, ErrorCode::decode, "Read media packet");
        if (packet->stream_index == index) {
            check_av(avcodec_send_packet(codec.get(), packet.get()), ErrorCode::decode, "Send audio packet");
            if (!receive_frames()) return finish();
        }
        av_packet_unref(packet.get());
    }
    const int flushed = avcodec_send_packet(codec.get(), nullptr);
    if (flushed != AVERROR_EOF) check_av(flushed, ErrorCode::decode, "Flush audio decoder");
    receive_frames();
    return finish();
}

std::optional<DecodeResult> decode_blocks_at(const std::filesystem::path& file, std::uint64_t first_frame,
    const AudioBlockCallback& callback, const DecodeOptions& options) {
    if (!first_frame) return decode_blocks(file, callback, options);
    if (!callback || (options.stream_index && *options.stream_index < 0)) {
        throw Error(ErrorCode::invalid_argument, "Invalid audio decode options");
    }
    const Input input(file);
    auto* format = input.format;
    const int index = options.stream_index ? *options.stream_index
        : av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (index < 0 || static_cast<unsigned int>(index) >= format->nb_streams
        || format->streams[index]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) {
        throw Error(ErrorCode::unsupported, "Requested audio stream is unavailable");
    }
    const auto& stream = *format->streams[index];
    const auto& parameters = *stream.codecpar;
    const auto* descriptor = avcodec_descriptor_get(parameters.codec_id);
    const std::string_view container = format->iformat->name;
    // Only uncompressed PCM has no encoder delay or priming: a frame index is then an exact byte position.
    const bool pcm = descriptor && std::string_view(descriptor->name).starts_with("pcm_")
        && av_get_exact_bits_per_sample(parameters.codec_id) > 0;
    if (!pcm || (container != "wav" && container != "w64" && container != "aiff") || parameters.sample_rate <= 0
        || (stream.start_time != AV_NOPTS_VALUE && stream.start_time != 0)) {
        return std::nullopt;
    }
    const AVRational frames_base{1, parameters.sample_rate};
    const auto target = av_rescale_q(static_cast<std::int64_t>(std::min<std::uint64_t>(first_frame, static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max() / 2))), frames_base,
        stream.time_base);
    if (static_cast<std::uint64_t>(av_rescale_q(target, stream.time_base, frames_base)) != first_frame
        || avformat_seek_file(format, index, target, target, target, AVSEEK_FLAG_ANY) < 0) {
        return std::nullopt;
    }
    const auto* decoder = avcodec_find_decoder(parameters.codec_id);
    if (!decoder) throw Error(ErrorCode::unsupported, "Decoder unavailable for selected audio stream");
    std::unique_ptr<AVCodecContext, AvDeleter<AVCodecContext, avcodec_free_context>> codec(avcodec_alloc_context3(decoder));
    std::unique_ptr<AVPacket, AvDeleter<AVPacket, av_packet_free>> packet(av_packet_alloc());
    std::unique_ptr<AVFrame, AvDeleter<AVFrame, av_frame_free>> frame(av_frame_alloc());
    if (!codec || !packet || !frame) throw std::bad_alloc();
    check_av(avcodec_parameters_to_context(codec.get(), &parameters), ErrorCode::decode, "Set decoder parameters");
    codec->pkt_timebase = stream.time_base;
    check_av(avcodec_open2(codec.get(), decoder, nullptr), ErrorCode::decode, "Open audio decoder");

    const auto limit = options.max_frames;
    detail::OperationCounter progress(OperationStage::decoding, OperationUnit::frames,
        limit ? std::optional{*limit > first_frame ? *limit - first_frame : 0} : std::nullopt, 4096);
    DecodeResult result{describe(stream)};
    result.frames_decoded = first_frame;
    std::optional<std::uint64_t> position; // Absolute frame of the next decoded sample.
    bool exact = true;
    bool delivered = false;
    if (limit && *limit <= first_frame) {
        result.end = DecodeEnd::frame_limit;
        progress.finish(0);
        return result;
    }
    std::vector<float> samples;
    std::vector<float> part;
    auto receive_frames = [&] {
        for (;;) {
            detail::check_operation_cancelled();
            const int status = avcodec_receive_frame(codec.get(), frame.get());
            if (status == AVERROR(EAGAIN) || status == AVERROR_EOF) return true;
            check_av(status, ErrorCode::decode, "Decode audio frame");
            if (frame->sample_rate != parameters.sample_rate || frame->ch_layout.nb_channels <= 0 || frame->nb_samples < 0) {
                throw Error(ErrorCode::decode, "Invalid decoded audio frame");
            }
            if (!position) {
                // The first frame after the seek must start at or before the target, at a known position.
                if (frame->pts == AV_NOPTS_VALUE || delivered) {
                    exact = false;
                    return false;
                }
                const auto start = av_rescale_q(frame->pts, stream.time_base, frames_base);
                if (start < 0 || static_cast<std::uint64_t>(start) > first_frame) {
                    exact = false;
                    return false;
                }
                position = static_cast<std::uint64_t>(start);
                result.track.sample_rate = frame->sample_rate;
                result.track.channels = frame->ch_layout.nb_channels;
                char layout[128]{};
                if (av_channel_layout_describe(&frame->ch_layout, layout, sizeof(layout)) >= 0) result.track.channel_layout = layout;
            }
            if (frame->ch_layout.nb_channels != result.track.channels) {
                throw Error(ErrorCode::unsupported, "Audio stream changes sample rate or channel count");
            }
            const auto count = static_cast<std::uint64_t>(frame->nb_samples);
            const auto skip = std::min(count, first_frame > *position ? first_frame - *position : 0);
            auto end = *position + count;
            if (limit) end = std::min(end, *limit);
            const auto begin = *position + skip;
            if (end > begin) {
                interleave(*frame, static_cast<std::size_t>(end - *position), samples);
                const auto channels = static_cast<std::size_t>(result.track.channels);
                part.assign(samples.begin() + static_cast<std::ptrdiff_t>(skip * channels), samples.end());
                const AudioBlock block{{part, result.track.sample_rate, result.track.channels}, begin,
                    seconds(frame->pts + av_rescale_q(static_cast<std::int64_t>(skip), frames_base, stream.time_base), stream.time_base),
                    seconds(1, stream.time_base)};
                delivered = true;
                result.frames_decoded = end;
                const bool keep_decoding = callback(block);
                progress.update(end - first_frame);
                if (!keep_decoding) {
                    result.end = DecodeEnd::stopped;
                    return false;
                }
            }
            *position += count;
            av_frame_unref(frame.get());
            if (limit && result.frames_decoded >= *limit && delivered) {
                result.end = DecodeEnd::frame_limit;
                return false;
            }
        }
    };
    for (;;) {
        detail::check_operation_cancelled();
        const int status = av_read_frame(format, packet.get());
        if (status == AVERROR_EOF) break;
        check_av(status, ErrorCode::decode, "Read media packet");
        if (packet->stream_index == index) {
            check_av(avcodec_send_packet(codec.get(), packet.get()), ErrorCode::decode, "Send audio packet");
            const bool more = receive_frames();
            av_packet_unref(packet.get());
            if (!exact) return std::nullopt;
            if (!more) {
                progress.finish(result.frames_decoded - first_frame);
                return result;
            }
        } else {
            av_packet_unref(packet.get());
        }
    }
    const int flushed = avcodec_send_packet(codec.get(), nullptr);
    if (flushed != AVERROR_EOF) check_av(flushed, ErrorCode::decode, "Flush audio decoder");
    receive_frames();
    if (!exact) return std::nullopt;
    progress.finish(result.frames_decoded - first_frame);
    return result;
}

DecodedAudio decode(const std::filesystem::path& file, const DecodeOptions& options) {
    AudioBuffer audio;
    auto result = decode_blocks(file, [&audio](const AudioBlock& block) {
        audio.interleaved.insert(audio.interleaved.end(), block.audio.interleaved.begin(), block.audio.interleaved.end());
        return true;
    }, options);
    audio.sample_rate = result.track.sample_rate;
    audio.channels = result.track.channels;
    return {std::move(audio), std::move(result)};
}

AudioBuffer resample(AudioView audio, int target_sample_rate) {
    if (audio.sample_rate <= 0 || target_sample_rate <= 0 || audio.channels <= 0
        || audio.interleaved.size() % static_cast<std::size_t>(audio.channels)) {
        throw Error(ErrorCode::invalid_argument, "Invalid audio resampling parameters");
    }
    AudioBuffer output{{}, target_sample_rate, audio.channels};
    if (audio.interleaved.empty()) return output;
    detail::OperationCounter progress(OperationStage::analyzing, OperationUnit::frames, audio.frame_count(), 16384);
    if (audio.sample_rate == target_sample_rate) {
        const auto channels = static_cast<std::size_t>(audio.channels);
        output.interleaved.reserve(audio.interleaved.size());
        for (std::size_t offset = 0; offset < audio.frame_count();) {
            const auto frames = std::min<std::size_t>(16384, audio.frame_count() - offset);
            const auto samples = audio.interleaved.subspan(offset * channels, frames * channels);
            output.interleaved.insert(output.interleaved.end(), samples.begin(), samples.end());
            offset += frames;
            progress.update(offset);
        }
        progress.finish(audio.frame_count());
        return output;
    }
    SwrContext* raw = nullptr;
    AVChannelLayout layout{};
    av_channel_layout_default(&layout, audio.channels);
    const int setup = swr_alloc_set_opts2(&raw, &layout, AV_SAMPLE_FMT_FLT, target_sample_rate,
        &layout, AV_SAMPLE_FMT_FLT, audio.sample_rate, 0, nullptr);
    av_channel_layout_uninit(&layout);
    const std::unique_ptr<SwrContext, AvDeleter<SwrContext, swr_free>> converter(raw);
    check_av(setup, ErrorCode::unsupported, "Create audio resampler");
    check_av(swr_init(converter.get()), ErrorCode::unsupported, "Initialize audio resampler");
    const auto channels = static_cast<std::size_t>(audio.channels);
    std::vector<float> buffer;
    const auto convert = [&](std::size_t offset, int frames) {
        const int capacity = swr_get_out_samples(converter.get(), frames);
        check_av(capacity, ErrorCode::format, "Estimate resampler output size");
        if (static_cast<std::size_t>(capacity) > buffer.max_size() / channels) {
            throw Error(ErrorCode::format, "Resampler output too large");
        }
        buffer.resize(static_cast<std::size_t>(std::max(1, capacity)) * channels);
        auto* out = reinterpret_cast<std::uint8_t*>(buffer.data());
        const auto* in = reinterpret_cast<const std::uint8_t*>(audio.interleaved.data() + offset * channels);
        const auto count = swr_convert(converter.get(), &out, std::max(1, capacity), frames ? &in : nullptr, frames);
        check_av(count, ErrorCode::format, "Resample audio");
        output.interleaved.insert(output.interleaved.end(), buffer.data(), buffer.data() + static_cast<std::size_t>(count) * channels);
        return count;
    };
    for (std::size_t offset = 0; offset < audio.frame_count();) {
        const auto frames = std::min<std::size_t>(16384, audio.frame_count() - offset);
        convert(offset, static_cast<int>(frames));
        offset += frames;
        progress.update(offset);
    }
    while (convert(0, 0) > 0) detail::check_operation_cancelled();
    progress.finish(audio.frame_count());
    return output;
}

std::vector<InputFormat> input_formats() {
    std::vector<InputFormat> formats;
    void* cursor = nullptr;
    while (const auto* format = av_demuxer_iterate(&cursor)) {
        if (format->flags & AVFMT_NOFILE) continue;
        formats.push_back({format->name, format->long_name ? format->long_name : "",
            format->extensions ? format->extensions : ""});
    }
    return formats;
}

std::string ffmpeg_version() { return av_version_info(); }

} // namespace cy::audio
