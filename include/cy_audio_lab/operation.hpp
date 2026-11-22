#pragma once

#include <cy_audio_lab/export.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <stop_token>
#include <string_view>
#include <utility>

namespace cy::audio {

enum class OperationStage {
    hashing, decoding, analyzing, verifying_files, replaying_analyses, transferring_model, reading_case, writing_case
};
enum class OperationUnit { bytes, frames, windows, items };

struct OperationProgress {
    OperationStage stage{};
    OperationUnit unit{};
    std::uint64_t completed{};
    std::optional<std::uint64_t> total;
    std::string_view item; // Valid only during the callback.
};

struct OperationControl {
    std::stop_token stop;
    std::function<void(const OperationProgress&)> progress;
};

namespace detail {

class OperationScope {
public:
    CYAUDIOLAB_API explicit OperationScope(const OperationControl& control);
    CYAUDIOLAB_API ~OperationScope();
    OperationScope(const OperationScope&) = delete;
    OperationScope& operator=(const OperationScope&) = delete;

private:
    const OperationControl* previous_{};
};

} // namespace detail

// Applies control to synchronous library calls on the current thread. Progress is synchronous.
template<class Function>
decltype(auto) with_operation_control(const OperationControl& control, Function&& function) {
    const detail::OperationScope scope(control);
    return std::invoke(std::forward<Function>(function));
}

} // namespace cy::audio
