#pragma once

#include <cy_audio_lab/audio.hpp>

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}

#include <array>
#include <iosfwd>
#include <memory>
#include <string_view>

namespace cy::audio::detail {

[[nodiscard]] std::string sha256_stream(std::istream& file, std::optional<std::uint64_t> size = {});

class Sha256 {
public:
    Sha256() : context_(av_sha_alloc(), av_free) {
        if (!context_) throw std::bad_alloc();
        if (av_sha_init(context_.get(), 256) < 0) throw Error(ErrorCode::unsupported, "SHA-256 unavailable");
    }

    void update(std::span<const std::uint8_t> bytes) {
        av_sha_update(context_.get(), bytes.data(), bytes.size());
    }

    [[nodiscard]] std::string finish() {
        std::array<std::uint8_t, 32> digest{};
        av_sha_final(context_.get(), digest.data());
        constexpr std::string_view hex = "0123456789abcdef";
        std::string result;
        result.reserve(64);
        for (const auto byte : digest) {
            result += hex[byte >> 4];
            result += hex[byte & 15];
        }
        return result;
    }

private:
    std::unique_ptr<AVSHA, decltype(&av_free)> context_;
};

} // namespace cy::audio::detail
