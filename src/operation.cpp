#include "operation_control.hpp"

namespace cy::audio::detail {

thread_local const OperationControl* active_operation{};

OperationScope::OperationScope(const OperationControl& control) : previous_(active_operation) {
    if (control.stop.stop_requested()) throw Error(ErrorCode::cancelled, "Operation cancelled");
    active_operation = &control;
}

OperationScope::~OperationScope() { active_operation = previous_; }

void report_operation_progress(const OperationProgress& progress) {
    check_operation_cancelled();
    if (active_operation && active_operation->progress) {
        const auto& control = *active_operation;
        // The callback can make independent calls without recursively reporting this operation's progress.
        const OperationControl independent;
        const OperationScope suspended(independent);
        control.progress(progress);
    }
    check_operation_cancelled();
}

} // namespace cy::audio::detail
