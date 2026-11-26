#pragma once

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

struct SDL_Process;

namespace cy::audio::desktop {

class Updater {
public:
    struct Result {
        int code{-1};
        std::string version;
        std::string detail;
    };

    explicit Updater(const std::filesystem::path& custom_data);
    [[nodiscard]] bool installed() const noexcept { return !cli_.empty(); }
    [[nodiscard]] bool busy() const noexcept { return worker_.joinable() || window_ != nullptr; }
    [[nodiscard]] Result startup() const;
    [[nodiscard]] bool open_window(bool rollback, const std::string& language);
    void ready(bool automatic_check);
    [[nodiscard]] std::optional<Result> poll();

private:
    struct DestroyProcess { void operator()(SDL_Process*) const noexcept; };
    std::filesystem::path cli_, ui_;
    std::string relaunch_args_;
    std::unique_ptr<SDL_Process, DestroyProcess> window_;
    std::mutex mutex_;
    std::optional<Result> result_;
    std::jthread worker_;
};

} // namespace cy::audio::desktop
