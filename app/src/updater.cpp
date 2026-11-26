#include "updater.hpp"

#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <sstream>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace cy::audio::desktop {
namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;

std::string utf8(const fs::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

SDL_Process* launch(const fs::path& executable, const std::vector<std::string>& arguments, bool read_output) {
    const auto program = utf8(executable);
    const auto directory = utf8(executable.parent_path());
    std::vector<const char*> argv{program.c_str()};
    for (const auto& argument : arguments) argv.push_back(argument.c_str());
    argv.push_back(nullptr);
    const auto props = SDL_CreateProperties();
    const bool configured = props && SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data())
        && SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, directory.c_str())
        && SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true)
        && (!read_output || (SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP)
            && SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true)));
    auto* process = configured ? SDL_CreateProcessWithProperties(props) : nullptr;
    SDL_DestroyProperties(props);
    return process;
}

Updater::Result run(const fs::path& cli, const std::vector<std::string>& arguments,
    std::chrono::seconds timeout, std::stop_token stop = {}) {
    std::unique_ptr<SDL_Process, decltype(&SDL_DestroyProcess)> child(launch(cli, arguments, true), SDL_DestroyProcess);
    if (!child) return {-1, {}, SDL_GetError()};
    auto* pipe = SDL_GetProcessOutput(child.get());
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    std::string output;
    constexpr std::size_t output_limit = 1024 * 1024;
    const auto read = [&] {
        char buffer[4096];
        while (!stop.stop_requested() && output.size() < output_limit) {
            const auto bytes = SDL_ReadIO(pipe, buffer, sizeof(buffer));
            if (!bytes) break;
            output.append(buffer, bytes);
        }
    };
    while (pipe && !stop.stop_requested() && output.size() < output_limit && std::chrono::steady_clock::now() < deadline) {
        read();
        if (SDL_WaitProcess(child.get(), false, nullptr)) {
            read();
            // Detached children return no OS exit status through SDL. CyInstaller includes it in the final event.
            auto result = nlohmann::json::object();
            std::istringstream lines(std::move(output));
            for (std::string line; std::getline(lines, line);) {
                auto event = nlohmann::json::parse(line, nullptr, false);
                if (event.is_object() && event.value("type", "") == std::string_view("result")) result = std::move(event);
            }
            return {result.value("code", -1), result.value("latest_version", ""),
                result.value("message", "CyInstaller did not return a result.")};
        }
        SDL_Delay(15);
    }
    if (SDL_KillProcess(child.get(), true)) SDL_WaitProcess(child.get(), true, nullptr);
    return {-1, {}, stop.stop_requested() ? "CyInstaller cancelled." : "CyInstaller did not finish in time."};
}
} // namespace

Updater::Updater(const fs::path& custom_data) {
#ifdef _WIN32
    if (const auto* base = SDL_GetBasePath()) {
        const auto root = fs::u8path(base) / "_cyinstall";
        std::error_code error;
        if (fs::is_regular_file(root / "app-install.json", error) && fs::is_regular_file(root / "cyinstall.exe", error)) {
            cli_ = root / "cyinstall.exe";
            ui_ = root / "cyinstall-ui.exe";
        }
    }
#endif
    if (!custom_data.empty()) {
        auto path = utf8(fs::absolute(custom_data));
        const auto trailing_slash = path.size() - (path.find_last_not_of('\\') + 1);
        path.append(trailing_slash, '\\');
        relaunch_args_ = "--data-dir \"" + path + '"';
    }
}

void Updater::DestroyProcess::operator()(SDL_Process* process) const noexcept { SDL_DestroyProcess(process); }

Updater::Result Updater::startup() const {
    if (!installed()) return {0, {}, {}};
    return run(cli_, {"--json", "--non-interactive", "startup"}, 8s);
}

bool Updater::open_window(bool rollback, const std::string& language) {
#ifdef _WIN32
    if (!installed() || busy()) return false;
    std::vector<std::string> args = rollback ? std::vector<std::string>{"startup"} : std::vector<std::string>{"update", "ui"};
    args.insert(args.end(), {"--wait-pid", std::to_string(GetCurrentProcessId()), "--relaunch", "--lang", language});
    if (!relaunch_args_.empty()) args.insert(args.end(), {"--relaunch-args", relaunch_args_});
    window_.reset(launch(ui_, args, false));
    return window_ != nullptr;
#else
    static_cast<void>(rollback);
    static_cast<void>(language);
    return false;
#endif
}

void Updater::ready(bool automatic_check) {
    if (!installed() || busy()) return;
    worker_ = std::jthread([this, automatic_check](std::stop_token stop) {
        Result result;
        try {
            result = run(cli_, {"--json", "--non-interactive", "confirm"}, 8s, stop);
            if (result.code == 0 && automatic_check && !stop.stop_requested()) {
                result = run(cli_, {"--json", "--non-interactive", "check", "--auto"}, 45s, stop);
            }
        } catch (const std::exception& error) {
            result = {-1, {}, error.what()};
        }
        std::lock_guard lock(mutex_);
        result_ = std::move(result);
    });
}

std::optional<Updater::Result> Updater::poll() {
    if (window_ && SDL_WaitProcess(window_.get(), false, nullptr)) window_.reset();
    std::optional<Result> result;
    {
        std::lock_guard lock(mutex_);
        result.swap(result_);
    }
    if (result) worker_.join();
    return result;
}

} // namespace cy::audio::desktop
