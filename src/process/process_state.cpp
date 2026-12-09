#include "process/process_state.hpp"

namespace sched {

std::string_view toString(ProcessState state) noexcept {
    switch (state) {
        case ProcessState::New:        return "NEW";
        case ProcessState::Ready:      return "READY";
        case ProcessState::Running:    return "RUNNING";
        case ProcessState::Waiting:    return "WAITING";
        case ProcessState::Terminated: return "TERMINATED";
    }
    return "UNKNOWN";
}

// Compile-time checks of the transition table.
static_assert(isValidTransition(ProcessState::New, ProcessState::Ready));
static_assert(!isValidTransition(ProcessState::New, ProcessState::Running));
static_assert(!isValidTransition(ProcessState::Waiting, ProcessState::Running));
static_assert(!isValidTransition(ProcessState::Running, ProcessState::Running));
static_assert(!isValidTransition(ProcessState::Terminated, ProcessState::Ready));
static_assert(isForcedTermination(ProcessState::Waiting, ProcessState::Terminated));
static_assert(!isForcedTermination(ProcessState::Running, ProcessState::Terminated));

}  // namespace sched
