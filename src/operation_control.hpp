#pragma once

#include <cy_audio_lab/audio.hpp>

namespace cy::audio::detail {

extern thread_local const OperationControl* active_operation;

inline std::stop_token operation_stop_token() noexcept {
    return active_operation ? active_operation->stop : std::stop_token{};
}

inline bool operation_stop_requested() noexcept {
    return active_operation && active_operation->stop.stop_requested();
}

inline void check_operation_cancelled() {
    if (operation_stop_requested()) throw Error(ErrorCode::cancelled, "Operation cancelled");
}

class OperationStop {
public:
    explicit OperationStop(std::stop_token explicit_stop) : token_(std::move(explicit_stop)) {
        const auto active = operation_stop_token();
        if (!token_.stop_possible()) {
            token_ = active;
        } else if (active.stop_possible() && token_ != active) {
            combined_ = std::stop_source{};
            explicit_callback_.emplace(token_, Forward{combined_});
            active_callback_.emplace(active, Forward{combined_});
            token_ = combined_.get_token();
        }
    }

    [[nodiscard]] std::stop_token token() const noexcept { return token_; }

private:
    struct Forward {
        std::stop_source& target;
        void operator()() const noexcept { target.request_stop(); }
    };

    std::stop_token token_;
    std::stop_source combined_{std::nostopstate};
    std::optional<std::stop_callback<Forward>> explicit_callback_;
    std::optional<std::stop_callback<Forward>> active_callback_;
};

void report_operation_progress(const OperationProgress& progress);

class OperationCounter {
public:
    OperationCounter(OperationStage stage, OperationUnit unit, std::optional<std::uint64_t> total, std::uint64_t interval = 1)
        : event_{stage, unit, 0, total, {}}, interval_(interval) {
        report_operation_progress(event_);
    }

    void update(std::uint64_t completed, std::string_view item = {}) {
        check_operation_cancelled();
        if (!active_operation || !active_operation->progress || completed - event_.completed < interval_) return;
        event_.completed = completed;
        event_.item = item;
        report_operation_progress(event_);
    }

    void finish(std::uint64_t completed) {
        check_operation_cancelled();
        if (event_.completed == completed && event_.total == completed) return;
        event_.completed = completed;
        event_.total = completed;
        event_.item = {};
        report_operation_progress(event_);
    }

private:
    OperationProgress event_;
    std::uint64_t interval_;
};

} // namespace cy::audio::detail
