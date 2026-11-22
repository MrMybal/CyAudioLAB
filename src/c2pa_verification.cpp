#include "c2pa_verification.hpp"
#include "operation_control.hpp"

#ifdef CYAUDIOLAB_C2PA
#include "sha256.hpp"

#include <c2pa.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cerrno>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <utility>
#endif

namespace cy::audio {

#ifdef CYAUDIOLAB_C2PA
namespace {

template<class T>
using SdkHandle = std::unique_ptr<T, decltype(&c2pa_free)>;

std::string sdk_error() {
    const SdkHandle<char> message(c2pa_error(), c2pa_free);
    return message ? message.get() : "Unknown C2PA SDK error";
}

struct AssetStream {
    std::ifstream input;
    std::mutex mutex;
    std::stop_token stop;
};

intptr_t stream_failure() noexcept {
    errno = EIO;
    return -1;
}

intptr_t read_asset(StreamContext* opaque, uint8_t* data, intptr_t count) noexcept {
    try {
        auto& asset = *reinterpret_cast<AssetStream*>(opaque);
        if (asset.stop.stop_requested()) return stream_failure();
        const std::lock_guard lock(asset.mutex);
        if (asset.input.eof() && !asset.input.bad()) return 0;
        asset.input.read(reinterpret_cast<char*>(data), static_cast<std::streamsize>(count));
        if (asset.input.bad() || (asset.input.fail() && !asset.input.eof())) return stream_failure();
        return static_cast<intptr_t>(asset.input.gcount());
    } catch (...) {
        return stream_failure();
    }
}

intptr_t seek_asset(StreamContext* opaque, intptr_t offset, C2paSeekMode mode) noexcept {
    try {
        auto& asset = *reinterpret_cast<AssetStream*>(opaque);
        if (asset.stop.stop_requested()) return stream_failure();
        const std::lock_guard lock(asset.mutex);
        const auto direction = mode == Start ? std::ios::beg : mode == Current ? std::ios::cur : std::ios::end;
        if (asset.input.bad()) return stream_failure();
        asset.input.clear();
        asset.input.seekg(static_cast<std::streamoff>(offset), direction);
        const auto position = static_cast<std::streamoff>(asset.input.tellg());
        if (position < 0 || position > std::numeric_limits<intptr_t>::max()) return stream_failure();
        return static_cast<intptr_t>(position);
    } catch (...) {
        return stream_failure();
    }
}

const char* audio_mime_type(const std::filesystem::path& path) {
    auto extension = path.extension().u8string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](char8_t letter) {
        return letter >= u8'A' && letter <= u8'Z' ? static_cast<char8_t>(letter + u8'a' - u8'A') : letter;
    });
    if (extension == u8".wav" || extension == u8".bwf") return "audio/wav";
    if (extension == u8".mp3") return "audio/mpeg";
    if (extension == u8".flac") return "audio/flac";
    if (extension == u8".m4a") return "audio/mp4";
    if (extension == u8".mp4") return "video/mp4";
    if (extension == u8".mov") return "video/quicktime";
    if (extension == u8".avi") return "video/avi";
    return nullptr;
}

SdkHandle<C2paContext> verification_context(const C2paVerificationOptions& options) {
    nlohmann::json settings_json = {
        {"core", {
            {"allowed_network_hosts", nlohmann::json::array()},
            // CAWG identity resolution has a separate network policy.
            {"decode_identity_assertions", false},
        }},
        {"verify", {
            {"verify_after_reading", true}, {"verify_trust", true},
            {"remote_manifest_fetch", false}, {"ocsp_fetch", false},
        }},
    };
    if (!options.trusted_roots_pem.empty()) {
        settings_json["trust"]["anchors"] = nlohmann::json::array({{
            {"trust_kind", "manifest"}, {"trust_anchors", options.trusted_roots_pem},
        }});
    }
    const auto config = settings_json.dump();
    const SdkHandle<C2paSettings> settings(c2pa_settings_new(), c2pa_free);
    SdkHandle<C2paContextBuilder> builder(c2pa_context_builder_new(), c2pa_free);
    if (!settings || !builder || c2pa_settings_update_from_string(settings.get(), config.c_str(), "json") != 0 ||
        c2pa_context_builder_set_settings(builder.get(), settings.get()) != 0) {
        return {nullptr, c2pa_free};
    }
    return {c2pa_context_builder_build(builder.release()), c2pa_free};
}

std::vector<unsigned char> read_sidecar(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = static_cast<std::streamoff>(file.tellg());
    if (size < 0 || static_cast<std::uintmax_t>(size) > std::vector<unsigned char>().max_size() ||
        size > std::numeric_limits<std::streamsize>::max()) {
        throw Error(ErrorCode::io, "Cannot open or size the C2PA sidecar");
    }
    std::vector<unsigned char> data(static_cast<std::size_t>(size));
    if (!data.empty() && !file.seekg(0).read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size))) {
        throw Error(ErrorCode::io, "Cannot read the C2PA sidecar");
    }
    return data;
}

void check_source_bytes(std::ifstream& input, const SourceFile& expected) {
    if (input.bad()) throw Error(ErrorCode::io, "Cannot read C2PA case source");
    input.clear();
    input.seekg(0, std::ios::end);
    const auto size = static_cast<std::streamoff>(input.tellg());
    if (size < 0) throw Error(ErrorCode::io, "Cannot determine C2PA case source size");
    if (static_cast<std::uintmax_t>(size) != expected.byte_size ||
        detail::sha256_stream(input.seekg(0)) != expected.sha256) {
        throw Error(ErrorCode::integrity, "C2PA case source failed its size or SHA-256 check");
    }
    input.clear();
    if (!input.seekg(0)) throw Error(ErrorCode::io, "Cannot rewind C2PA case source");
}

} // namespace
#endif

bool c2pa_available() noexcept {
#ifdef CYAUDIOLAB_C2PA
    return true;
#else
    return false;
#endif
}

ProvenanceResult verify_c2pa(const std::filesystem::path& path, const C2paVerificationOptions& options) {
    return detail::verify_c2pa_inputs(path, options, nullptr, {});
}

ProvenanceResult detail::verify_c2pa_inputs(const std::filesystem::path& path, const C2paVerificationOptions& options,
    const SourceFile* expected_source, std::optional<std::string_view> expected_sidecar_sha256) {
    check_operation_cancelled();
    ProvenanceResult result;
    result.provider = "C2PA";
#ifdef CYAUDIOLAB_C2PA
    const SdkHandle<char> version(c2pa_version(), c2pa_free);
    if (version) result.provider_version = version.get();
    const auto* mime = audio_mime_type(path);
    if (!mime) {
        result.diagnostics.emplace_back("Unsupported file extension for audio C2PA verification");
        if (!expected_source) return result;
    }
    AssetStream asset{std::ifstream(path, std::ios::binary), {}, operation_stop_token()};
    if (!asset.input) throw Error(ErrorCode::io, "Cannot open the audio file for C2PA verification");
    if (expected_source) check_source_bytes(asset.input, *expected_source);

    // Hash the same buffer that will be passed to the SDK for verification.
    const auto sidecar = options.sidecar ? read_sidecar(*options.sidecar) : std::vector<unsigned char>{};
    if (options.sidecar) {
        result.origin = ProvenanceOrigin::sidecar;
        Sha256 digest;
        auto remaining = std::span(sidecar);
        while (!remaining.empty()) {
            check_operation_cancelled();
            const auto batch = remaining.first(std::min<std::size_t>(remaining.size(), 64 * 1024));
            digest.update(batch);
            remaining = remaining.subspan(batch.size());
        }
        result.sidecar_sha256 = digest.finish();
        if (expected_sidecar_sha256 && *result.sidecar_sha256 != *expected_sidecar_sha256) {
            throw Error(ErrorCode::integrity, "C2PA sidecar failed its SHA-256 check");
        }
    }
    if (!mime) return result;

    const std::unique_ptr<C2paStream, decltype(&c2pa_release_stream)> stream(
        c2pa_create_stream(reinterpret_cast<StreamContext*>(&asset), read_asset, seek_asset,
            [](StreamContext*, const uint8_t*, intptr_t) { return stream_failure(); },
            [](StreamContext*) -> intptr_t { return 0; }), c2pa_release_stream);
    if (!stream) {
        result.diagnostics.push_back(sdk_error());
        return result;
    }
    auto context = verification_context(options);
    if (!context) {
        result.diagnostics.push_back(sdk_error());
        return result;
    }
    SdkHandle<C2paReader> reader(c2pa_reader_from_context(context.get()), c2pa_free);
    if (!reader) {
        result.diagnostics.push_back(sdk_error());
        return result;
    }

    SdkHandle<C2paReader> verified(nullptr, c2pa_free);
    if (options.sidecar) {
        if (sidecar.empty()) {
            result.status = ProvenanceStatus::invalid;
            result.diagnostics.emplace_back("Empty C2PA sidecar");
            return result;
        }
        verified.reset(c2pa_reader_with_manifest_data_and_stream(reader.release(), mime, stream.get(),
            sidecar.data(), sidecar.size()));
    } else {
        verified.reset(c2pa_reader_with_stream(reader.release(), mime, stream.get()));
    }
    check_operation_cancelled();
    if (!verified) {
        const auto message = sdk_error();
        if (expected_source) check_source_bytes(asset.input, *expected_source);
        if (message.starts_with("Io:")) throw Error(ErrorCode::io, message);
        if (!options.sidecar && message.starts_with("ManifestNotFound:")) {
            result.status = ProvenanceStatus::missing;
        } else if (!message.starts_with("NotSupported:") && !message.starts_with("Remote:")) {
            result.status = ProvenanceStatus::invalid;
        }
        result.diagnostics.push_back(message);
        return result;
    }

    const SdkHandle<char> report(c2pa_reader_json(verified.get()), c2pa_free);
    if (expected_source) check_source_bytes(asset.input, *expected_source);
    if (!report) {
        result.diagnostics.push_back(sdk_error());
        return result;
    }
    auto parsed = import_c2pa_validation_report(report.get());
    parsed.provider_version = std::move(result.provider_version);
    parsed.sidecar_sha256 = std::move(result.sidecar_sha256);
    if (options.sidecar) parsed.origin = ProvenanceOrigin::sidecar;
    else if (c2pa_reader_is_embedded(verified.get())) parsed.origin = ProvenanceOrigin::embedded;
    return parsed;
#else
    (void)path;
    (void)options;
    if (expected_source) throw Error(ErrorCode::unsupported, "CyAudioLab was built without the C2PA SDK");
    (void)expected_sidecar_sha256;
    result.diagnostics.emplace_back("CyAudioLab was built without the C2PA SDK");
    return result;
#endif
}

} // namespace cy::audio
