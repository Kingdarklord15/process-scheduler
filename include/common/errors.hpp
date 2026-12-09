#pragma once

#include <stdexcept>
#include <string>

#include "common/types.hpp"

namespace sched {

/// Root of every exception the simulator throws on purpose.
class SchedulerError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// A process description is malformed (bad bursts, negative arrival, ...).
class InvalidProcessSpec : public SchedulerError {
public:
    using SchedulerError::SchedulerError;
};

/// A state change that the process state machine does not allow.
class InvalidStateTransition : public SchedulerError {
public:
    using SchedulerError::SchedulerError;
};

/// An operation that is valid in principle but not in the current state
/// (e.g. running a process that is not RUNNING, releasing unheld resources).
class InvalidOperation : public SchedulerError {
public:
    using SchedulerError::SchedulerError;
};

/// An event for a process carries a time earlier than its last recorded event.
class TimeOrderViolation : public SchedulerError {
public:
    using SchedulerError::SchedulerError;
};

/// Lookup of a PID that is not in the process table.
class ProcessNotFound : public SchedulerError {
public:
    explicit ProcessNotFound(Pid pid);
    [[nodiscard]] Pid pid() const noexcept { return pid_; }

private:
    Pid pid_;
};

}  // namespace sched
