#include <cy_audio_lab/models.hpp>
#include <cy_audio_lab/evidence.hpp>

#include "operation_control.hpp"

#if defined(CYAUDIOLAB_MODEL_DOWNLOADS) && defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#elif defined(CYAUDIOLAB_MODEL_DOWNLOADS)
#include <curl/curl.h>
#endif

#include <array>
#include <cmath>
#include <exception>
#include <fstream>
#include <memory>
#include <random>

namespace cy::audio {
namespace {

bool safe_token(std::string_view value) {
    return !value.empty() && value.size() <= 80 && value.front() != '.' && value.back() != '.'
        && value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == std::string_view::npos;
}

void validate_model(const ModelDescriptor& model) {
    if (!safe_token(model.id) || !safe_token(model.version) || model.license.empty() || model.byte_size == 0
        || model.sha256.size() != 64 || model.sha256.find_first_not_of("0123456789abcdef") != std::string::npos
        || model.task < ModelTask::synthetic_speech || model.task > ModelTask::watermark) {
        throw Error(ErrorCode::invalid_argument, "Invalid model descriptor");
    }
}

void check_stop(std::stop_token stop) {
    detail::check_operation_cancelled();
    if (stop.stop_requested()) throw Error(ErrorCode::cancelled, "Model operation cancelled");
}

std::filesystem::path resource_path(const std::filesystem::path& directory, const ModelDescriptor& model) {
    return directory / model.sha256.substr(0, 2) / (model.sha256 + ".bin");
}

class Stage {
public:
    explicit Stage(const std::filesystem::path& destination) {
        std::error_code error;
        std::filesystem::create_directories(destination.parent_path(), error);
        if (error) throw Error(ErrorCode::io, "Cannot create model directory: " + error.message());
        std::random_device random;
        for (int attempt = 0; attempt < 20; ++attempt) {
            auto candidate = destination.parent_path() / (".download-" + std::to_string(random()) + "-" + std::to_string(random()));
            if (std::filesystem::create_directory(candidate, error)) {
                folder_ = std::move(candidate);
                return;
            }
            if (error && error != std::errc::file_exists) break;
        }
        throw Error(ErrorCode::io, "Cannot create a temporary model directory");
    }

    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    ~Stage() {
        std::error_code error;
        std::filesystem::remove(path(), error);
        std::filesystem::remove(folder_, error);
    }

    [[nodiscard]] std::filesystem::path path() const { return folder_ / "weights.part"; }

private:
    std::filesystem::path folder_;
};

bool verified(const std::filesystem::path& path, const ModelDescriptor& model) {
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error == std::errc::no_such_file_or_directory) return false;
    if (error) throw Error(ErrorCode::io, "Cannot inspect model file: " + error.message());
    return size == model.byte_size && sha256(path) == model.sha256;
}

void publish(const Stage& stage, const std::filesystem::path& destination, const ModelDescriptor& model,
    std::stop_token stop) {
    if (!verified(stage.path(), model)) throw Error(ErrorCode::integrity, "Downloaded model failed size or SHA-256 verification");
    check_stop(stop);
    std::error_code error;
    std::filesystem::rename(stage.path(), destination, error);
    if (error && !verified(destination, model)) throw Error(ErrorCode::io, "Cannot publish model file: " + error.message());
}

struct Transfer {
    std::ofstream output;
    std::uint64_t total{};
    std::uint64_t written{};
    const DownloadProgress& progress;
    std::stop_token stop;
    detail::OperationCounter operation;

    void write(const char* data, std::size_t count) {
        check_stop(stop);
        if (count > total - written) throw Error(ErrorCode::integrity, "Model response exceeds declared size");
        if (!output.write(data, static_cast<std::streamsize>(count))) throw Error(ErrorCode::io, "Cannot write temporary model file");
        written += count;
        if (progress) progress(written, total);
        operation.update(written);
    }
};

#if defined(CYAUDIOLAB_MODEL_DOWNLOADS) && defined(_WIN32)

using InternetHandle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

[[noreturn]] void network_failure(const char* operation) {
    const auto code = GetLastError();
    throw Error(ErrorCode::network, std::string(operation) + " failed (WinHTTP " + std::to_string(code) + ")");
}

void transfer_https(const std::string& url, Transfer& transfer) {
    if (url.size() > 8192 || url.find('\0') != std::string::npos) throw Error(ErrorCode::invalid_argument, "Invalid model URL");
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, url.data(), static_cast<int>(url.size()), nullptr, 0);
    if (length <= 0) throw Error(ErrorCode::invalid_argument, "Invalid model URL encoding");
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, url.data(), static_cast<int>(url.size()), wide.data(), length);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    parts.dwUserNameLength = parts.dwPasswordLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &parts)
        || parts.nScheme != INTERNET_SCHEME_HTTPS || !parts.dwHostNameLength
        || parts.dwUserNameLength || parts.dwPasswordLength || wide.find(L'#') != std::wstring::npos) {
        throw Error(ErrorCode::invalid_argument, "Expected an HTTPS model URL without credentials or fragment");
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring resource = parts.dwUrlPathLength ? std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength) : L"/";
    if (parts.dwExtraInfoLength) resource.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

    InternetHandle session(WinHttpOpen(L"CyAudioLab/0.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0), WinHttpCloseHandle);
    if (!session) network_failure("Open HTTP session");
    if (!WinHttpSetTimeouts(session.get(), 15000, 15000, 30000, 30000)) network_failure("Set HTTP timeouts");
    InternetHandle connection(WinHttpConnect(session.get(), host.c_str(), parts.nPort, 0), WinHttpCloseHandle);
    if (!connection) network_failure("Connect HTTPS");
    InternetHandle request(WinHttpOpenRequest(connection.get(), L"GET", resource.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
    if (!request) network_failure("Create HTTPS request");
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect))) {
        network_failure("Set redirect policy");
    }
    // Download public artifacts without selecting client certificates from the Windows store.
    if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_CLIENT_CERT_CONTEXT, WINHTTP_NO_CLIENT_CERT_CONTEXT, 0)) {
        network_failure("Disable TLS client authentication");
    }
    if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        || !WinHttpReceiveResponse(request.get(), nullptr)) network_failure("Get model");
    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX)) network_failure("Read HTTP status");
    if (status != 200) throw Error(ErrorCode::network, "Model server returned HTTP " + std::to_string(status));

    std::array<char, 64 * 1024> buffer{};
    for (;;) {
        check_stop(transfer.stop);
        DWORD received = 0;
        if (!WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &received)) network_failure("Read model response");
        if (!received) break;
        transfer.write(buffer.data(), received);
    }
}

#elif defined(CYAUDIOLAB_MODEL_DOWNLOADS)

void transfer_https(const std::string& url, Transfer& transfer) {
    if (url.size() > 8192 || url.find('\0') != std::string::npos) throw Error(ErrorCode::invalid_argument, "Invalid model URL");
    static const auto initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initialized != CURLE_OK) throw Error(ErrorCode::network, "Cannot initialize libcurl");
    const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> easy(curl_easy_init(), curl_easy_cleanup);
    const std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> parsed(curl_url(), curl_url_cleanup);
    if (!easy || !parsed) throw std::bad_alloc();
    if (curl_url_set(parsed.get(), CURLUPART_URL, url.c_str(), CURLU_DISALLOW_USER) != CURLUE_OK || url.find('#') != std::string::npos) {
        throw Error(ErrorCode::invalid_argument, "Expected an HTTPS model URL without credentials or fragment");
    }
    struct State {
        Transfer& target;
        std::exception_ptr error;
    } state{transfer, {}};
    const auto write = +[](char* bytes, std::size_t size, std::size_t count, void* opaque) noexcept -> std::size_t {
        auto& state = *static_cast<State*>(opaque);
        try {
            state.target.write(bytes, size * count);
            return size * count;
        } catch (...) {
            state.error = std::current_exception();
            return 0;
        }
    };
    const auto progress = +[](void* opaque, curl_off_t, curl_off_t, curl_off_t, curl_off_t) noexcept {
        return static_cast<Transfer*>(opaque)->stop.stop_requested() ? 1 : 0;
    };
    const auto set = [&](CURLoption option, auto value) {
        if (curl_easy_setopt(easy.get(), option, value) != CURLE_OK) throw Error(ErrorCode::network, "Cannot configure HTTPS model transfer");
    };
    set(CURLOPT_CURLU, parsed.get());
#if LIBCURL_VERSION_NUM >= 0x075500
    set(CURLOPT_PROTOCOLS_STR, "https");
    set(CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
    set(CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS));
    set(CURLOPT_REDIR_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS));
#endif
    set(CURLOPT_FOLLOWLOCATION, 1L);
    set(CURLOPT_MAXREDIRS, 5L);
    set(CURLOPT_FAILONERROR, 1L);
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_CONNECTTIMEOUT, 15L);
    set(CURLOPT_LOW_SPEED_LIMIT, 1L);
    set(CURLOPT_LOW_SPEED_TIME, 30L);
    set(CURLOPT_USERAGENT, "CyAudioLab/0.1");
    set(CURLOPT_WRITEFUNCTION, write);
    set(CURLOPT_WRITEDATA, &state);
    set(CURLOPT_XFERINFOFUNCTION, progress);
    set(CURLOPT_XFERINFODATA, &transfer);
    set(CURLOPT_NOPROGRESS, 0L);
    const auto result = curl_easy_perform(easy.get());
    if (state.error) std::rethrow_exception(state.error);
    check_stop(transfer.stop);
    if (result != CURLE_OK) throw Error(ErrorCode::network, "Model download failed: " + std::string(curl_easy_strerror(result)));
    long status = 0;
    if (curl_easy_getinfo(easy.get(), CURLINFO_RESPONSE_CODE, &status) != CURLE_OK || status != 200) {
        throw Error(ErrorCode::network, "Model server returned HTTP " + std::to_string(status));
    }
}

#endif

} // namespace

ModelStore::ModelStore(std::filesystem::path directory) : directory_(std::move(directory)) {
    if (directory_.empty()) throw Error(ErrorCode::invalid_argument, "Model directory is empty");
    std::error_code error;
    directory_ = std::filesystem::absolute(directory_, error);
    if (error) throw Error(ErrorCode::io, "Cannot resolve model directory: " + error.message());
}

ModelStore ModelStore::with_read_only_model(const ModelDescriptor& model, std::filesystem::path path) const {
    validate_model(model);
    if (!path.is_absolute()) throw Error(ErrorCode::invalid_argument, "Shared model path must be absolute");
    auto store = *this;
    store.shared_ = SharedModel{model.sha256, std::move(path)};
    return store;
}

std::optional<std::filesystem::path> ModelStore::installed(const ModelDescriptor& model) const {
    validate_model(model);
    if (shared_ && shared_->sha256 == model.sha256) {
        std::error_code error;
        if (std::filesystem::is_regular_file(shared_->path, error) && verified(shared_->path, model)) return shared_->path;
    }
    auto path = resource_path(directory_, model);
    if (!verified(path, model)) return {};
    return path;
}

std::filesystem::path ModelStore::install(const ModelDescriptor& model, const std::filesystem::path& downloaded_file,
    std::stop_token stop) const {
    const detail::OperationStop control(stop);
    stop = control.token();
    validate_model(model);
    check_stop(stop);
    if (const auto existing = installed(model)) return *existing;
    std::ifstream source(downloaded_file, std::ios::binary);
    if (!source) throw Error(ErrorCode::io, "Cannot open downloaded model");
    const auto destination = resource_path(directory_, model);
    const Stage stage(destination);
    const DownloadProgress progress;
    Transfer transfer{std::ofstream(stage.path(), std::ios::binary), model.byte_size, 0, progress, stop,
        {OperationStage::transferring_model, OperationUnit::bytes, model.byte_size, 64 * 1024}};
    if (!transfer.output) throw Error(ErrorCode::io, "Cannot open temporary model file");
    std::array<char, 64 * 1024> chunk{};
    while (source.read(chunk.data(), static_cast<std::streamsize>(chunk.size())) || source.gcount()) {
        check_stop(stop);
        transfer.write(chunk.data(), static_cast<std::size_t>(source.gcount()));
    }
    if (source.bad() || !source.eof()) throw Error(ErrorCode::io, "Cannot read downloaded model");
    transfer.output.close();
    if (!transfer.output) throw Error(ErrorCode::io, "Cannot close temporary model file");
    transfer.operation.finish(transfer.written);
    publish(stage, destination, model, stop);
    return destination;
}

std::filesystem::path ModelStore::download(const ModelDescriptor& model, const DownloadProgress& progress,
    std::stop_token stop, const ModelTransport& transport) const {
    const detail::OperationStop control(stop);
    stop = control.token();
    validate_model(model);
    check_stop(stop);
    if (const auto existing = installed(model)) return *existing;
    if (!model.url.starts_with("https://")) throw Error(ErrorCode::invalid_argument, "Model download requires an HTTPS URL");
#ifndef CYAUDIOLAB_MODEL_DOWNLOADS
    if (!transport) throw Error(ErrorCode::unsupported, "This build has built-in model downloads disabled");
#endif
    const auto destination = resource_path(directory_, model);
    const Stage stage(destination);
    Transfer transfer{std::ofstream(stage.path(), std::ios::binary), model.byte_size, 0, progress, stop,
        {OperationStage::transferring_model, OperationUnit::bytes, model.byte_size, 64 * 1024}};
    if (!transfer.output) throw Error(ErrorCode::io, "Cannot open temporary model file");
    if (transport) {
        transport(model.url, [&transfer](std::span<const std::byte> bytes) {
            if (!bytes.empty()) transfer.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        }, stop);
    }
#ifdef CYAUDIOLAB_MODEL_DOWNLOADS
    else {
        transfer_https(model.url, transfer);
    }
#endif
    transfer.output.close();
    if (!transfer.output) throw Error(ErrorCode::io, "Cannot close temporary model file");
    transfer.operation.finish(transfer.written);
    publish(stage, destination, model, stop);
    return destination;
}

ModelAnalysis analyze_with_model(const ModelStore& store, const ModelDescriptor& model, AudioView audio,
    const ModelRunner& runner, const Selection& selection, std::stop_token stop) {
    const detail::OperationStop control(stop);
    stop = control.token();
    if (!runner) throw Error(ErrorCode::invalid_argument, "Model runner is required");
    check_stop(stop);
    const auto installed = store.installed(model);
    if (!installed) throw Error(ErrorCode::integrity, "Model is missing or failed verification");
    const auto selected = select_audio(audio, selection);
    const auto frames = selection.frames.value_or(FrameRange{0, audio.frame_count()});
    ModelResult result;
    if (frames.begin == frames.end) {
        result.diagnostics.emplace_back("Selection contains no audio");
    } else {
        result = runner(model, *installed, selected.view(), stop);
    }
    check_stop(stop);
    if (result.score && !std::isfinite(*result.score)) throw Error(ErrorCode::format, "Model returned a non-finite score");
    for (auto& segment : result.segments) {
        if (segment.frames.begin >= segment.frames.end || segment.frames.end > selected.view().frame_count()
            || !std::isfinite(segment.score)) throw Error(ErrorCode::format, "Model returned an invalid scored segment");
        segment.frames.begin += frames.begin;
        segment.frames.end += frames.begin;
    }
    return {model.id, model.version, model.sha256, model.task, frames, selection.channel, std::move(result)};
}

} // namespace cy::audio
