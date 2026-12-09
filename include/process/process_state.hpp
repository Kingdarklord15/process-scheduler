#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace sched {

/// The five-state process model.
enum class ProcessState : std::uint8_t {
    New,
    Ready,
    Running,
    Waiting,     ///< blocked on I/O or a resource
    Terminated,
};

inline constexpr std::array<ProcessState, 5> kAllProcessStates{
    ProcessState::New, ProcessState::Ready, ProcessState::Running,
    ProcessState::Waiting, ProcessState::Terminated};

/// Upper-case name used in tables and logs ("READY", ...).
[[nodiscard]] std::string_view toString(ProcessState state) noexcept;

/// True if `from -> to` is a legal edge of the state machine.
///
/// Normal edges: NEW->READY, READY->RUNNING, RUNNING->READY, RUNNING->WAITING,
/// WAITING->READY, RUNNING->TERMINATED.
/// Forced-kill edges: NEW/READY/WAITING->TERMINATED (needed for cascade kills
/// and deadlock-recovery victims, which may be blocked).
[[nodiscard]] constexpr bool isValidTransition(ProcessState from, ProcessState to) noexcept {
    using S = ProcessState;
    switch (from) {
        case S::New:        return to == S::Ready || to == S::Terminated;
        case S::Ready:      return to == S::Running || to == S::Terminated;
        case S::Running:    return to == S::Ready || to == S::Waiting || to == S::Terminated;
        case S::Waiting:    return to == S::Ready || to == S::Terminated;
        case S::Terminated: return false;
    }
    return false;
}

/// True for edges into TERMINATED that do not come from RUNNING.
[[nodiscard]] constexpr bool isForcedTermination(ProcessState from, ProcessState to) noexcept {
    return to == ProcessState::Terminated && from != ProcessState::Running &&
           from != ProcessState::Terminated;
}

/// A process that has been admitted and has not yet terminated.
[[nodiscard]] constexpr bool isActive(ProcessState s) noexcept {
    return s == ProcessState::Ready || s == ProcessState::Running || s == ProcessState::Waiting;
}

}  // namespace sched
