#include "process/pcb.hpp"

#include <string>
#include <utility>

#include "common/errors.hpp"

namespace sched {

namespace {

std::size_t stateIndex(ProcessState s) noexcept { return static_cast<std::size_t>(s); }

ProcessSpec validatedSpec(Pid pid, ProcessSpec spec) {
    if (pid <= 0) {
        throw InvalidProcessSpec("PID must be positive, got " + std::to_string(pid));
    }
    validate(spec);
    if (spec.parent && *spec.parent == pid) {
        throw InvalidProcessSpec("process cannot be its own parent");
    }
    return spec;
}

}  // namespace

ProcessControlBlock::ProcessControlBlock(Pid pid, ProcessSpec spec)
    : ProcessControlBlock(ValidatedTag{}, pid, validatedSpec(pid, std::move(spec))) {}

ProcessControlBlock::ProcessControlBlock(ValidatedTag, Pid pid, ProcessSpec spec)
    : pid_(pid),
      name_(std::move(spec.name)),
      arrivalTime_(spec.arrivalTime),
      basePriority_(spec.priority),
      memoryKb_(spec.memoryKb),
      bursts_(std::move(spec.bursts)),
      category_(std::move(spec.category)),
      affinity_(spec.affinityMask),
      script_(std::move(spec.resources)),
      parent_(spec.parent),
      stateEnteredAt_(spec.arrivalTime),
      remainingInBurst_(bursts_[0].duration),
      remainingCpu_(bursts_.totalCpu()),
      effectivePriority_(spec.priority) {}

// ---- Family -------------------------------------------------------------------

void ProcessControlBlock::addChild(Pid child) {
    if (child == pid_) {
        throw InvalidOperation("process cannot be its own child");
    }
    children_.insert(child);
}

void ProcessControlBlock::removeChild(Pid child) { children_.erase(child); }

// ---- State machine --------------------------------------------------------------

void ProcessControlBlock::checkTime(SimTime now, const char* op) const {
    if (now < stateEnteredAt_) {
        throw TimeOrderViolation(std::string(op) + " on PID " + std::to_string(pid_) + " at t=" +
                                 std::to_string(now) + " is earlier than its last event at t=" +
                                 std::to_string(stateEnteredAt_));
    }
}

void ProcessControlBlock::enterState(ProcessState to, SimTime now) {
    timeInState_[stateIndex(state_)] += now - stateEnteredAt_;
    state_ = to;
    stateEnteredAt_ = now;
}

void ProcessControlBlock::transitionTo(ProcessState to, SimTime now, std::optional<CoreId> core) {
    const ProcessState from = state_;
    if (!isValidTransition(from, to)) {
        throw InvalidStateTransition("PID " + std::to_string(pid_) + ": illegal transition " +
                                     std::string(toString(from)) + " -> " +
                                     std::string(toString(to)));
    }
    if (isForcedTermination(from, to)) {
        throw InvalidOperation("PID " + std::to_string(pid_) + ": " + std::string(toString(from)) +
                               " -> TERMINATED is a forced termination; use kill()");
    }
    const bool dispatching = (from == ProcessState::Ready && to == ProcessState::Running);
    if (dispatching && !core) {
        throw InvalidOperation("PID " + std::to_string(pid_) + ": dispatch requires a core");
    }
    if (!dispatching && core) {
        throw InvalidOperation("PID " + std::to_string(pid_) +
                               ": a core may only be given when dispatching");
    }
    if (dispatching && *core < 0) {
        throw InvalidOperation("core id must be >= 0");
    }
    if (dispatching && !onCpuBurst()) {
        throw InvalidOperation("PID " + std::to_string(pid_) +
                               ": cannot dispatch, no CPU burst is pending");
    }
    if (from == ProcessState::Running && to == ProcessState::Terminated && !allBurstsComplete()) {
        throw InvalidOperation("PID " + std::to_string(pid_) +
                               ": cannot exit normally with bursts remaining; use kill()");
    }
    if (from == ProcessState::Running && to == ProcessState::Ready && !onCpuBurst()) {
        throw InvalidOperation("PID " + std::to_string(pid_) +
                               ": CPU burst finished; block for I/O or exit instead of re-queueing");
    }
    if (from == ProcessState::Waiting && to == ProcessState::Ready && onIoBurst()) {
        throw InvalidOperation("PID " + std::to_string(pid_) +
                               ": I/O burst still pending; call completeIoBurst() first");
    }
    checkTime(now, "transition");

    enterState(to, now);

    if (dispatching) {
        ++dispatches_;
        if (!firstRun_) firstRun_ = now;
        if (lastCore_ && *lastCore_ != *core) ++migrations_;
        assignedCore_ = core;
        lastCore_ = core;
    } else if (from == ProcessState::Running) {
        assignedCore_.reset();
        if (to == ProcessState::Ready) ++preemptions_;
    }
    if (to == ProcessState::Terminated) {
        completion_ = now;
    }
}

void ProcessControlBlock::kill(SimTime now) {
    if (state_ == ProcessState::Terminated) {
        throw InvalidStateTransition("PID " + std::to_string(pid_) + " is already TERMINATED");
    }
    checkTime(now, "kill");
    enterState(ProcessState::Terminated, now);
    assignedCore_.reset();
    killed_ = true;
    completion_ = now;
}

// ---- Bursts -----------------------------------------------------------------------

bool ProcessControlBlock::onCpuBurst() const noexcept {
    return !allBurstsComplete() && bursts_[burstIndex_].type == BurstType::Cpu;
}

bool ProcessControlBlock::onIoBurst() const noexcept {
    return !allBurstsComplete() && bursts_[burstIndex_].type == BurstType::Io;
}

void ProcessControlBlock::advanceBurstCursor() noexcept {
    ++burstIndex_;
    remainingInBurst_ = allBurstsComplete() ? 0 : bursts_[burstIndex_].duration;
}

bool ProcessControlBlock::runFor(SimTime ticks) {
    if (state_ != ProcessState::Running) {
        throw InvalidOperation("PID " + std::to_string(pid_) + ": runFor requires RUNNING, state is " +
                               std::string(toString(state_)));
    }
    if (!onCpuBurst()) {
        throw InvalidOperation("PID " + std::to_string(pid_) + ": no CPU burst to run");
    }
    if (ticks <= 0 || ticks > remainingInBurst_) {
        throw InvalidOperation("PID " + std::to_string(pid_) + ": runFor(" + std::to_string(ticks) +
                               ") outside (0, " + std::to_string(remainingInBurst_) + "]");
    }
    remainingInBurst_ -= ticks;
    remainingCpu_ -= ticks;
    if (remainingInBurst_ == 0) {
        advanceBurstCursor();
        return true;
    }
    return false;
}

void ProcessControlBlock::completeIoBurst(SimTime now) {
    if (state_ != ProcessState::Waiting || !onIoBurst()) {
        throw InvalidOperation("PID " + std::to_string(pid_) +
                               ": completeIoBurst requires WAITING on an I/O burst");
    }
    checkTime(now, "completeIoBurst");
    const SimTime elapsed = now - stateEnteredAt_;
    if (elapsed < remainingInBurst_) {
        throw InvalidOperation("PID " + std::to_string(pid_) + ": I/O completes after " +
                               std::to_string(remainingInBurst_) + " ticks, only " +
                               std::to_string(elapsed) + " elapsed");
    }
    advanceBurstCursor();
}

// ---- Resources ----------------------------------------------------------------------

std::int32_t ProcessControlBlock::heldCount(ResourceId r) const {
    const auto it = held_.find(r);
    return it == held_.end() ? 0 : it->second;
}

void ProcessControlBlock::recordAllocation(ResourceId r, std::int32_t count) {
    if (count <= 0) throw InvalidOperation("allocation count must be positive");
    held_[r] += count;
}

void ProcessControlBlock::recordRelease(ResourceId r, std::int32_t count) {
    if (count <= 0) throw InvalidOperation("release count must be positive");
    const auto it = held_.find(r);
    const std::int32_t have = (it == held_.end()) ? 0 : it->second;
    if (count > have) {
        throw InvalidOperation("PID " + std::to_string(pid_) + " releases " + std::to_string(count) +
                               " of resource " + std::to_string(r) + " but holds " +
                               std::to_string(have));
    }
    it->second -= count;
    if (it->second == 0) held_.erase(it);
}

// ---- Metrics -------------------------------------------------------------------------

SimTime ProcessControlBlock::timeInState(ProcessState s) const noexcept {
    return timeInState_[stateIndex(s)];
}

std::optional<SimTime> ProcessControlBlock::turnaroundTime() const noexcept {
    if (!completion_) return std::nullopt;
    return *completion_ - arrivalTime_;
}

std::optional<SimTime> ProcessControlBlock::responseTime() const noexcept {
    if (!firstRun_) return std::nullopt;
    return *firstRun_ - arrivalTime_;
}

std::optional<SimTime> ProcessControlBlock::waitingTime() const noexcept {
    if (!completion_ || killed_) return std::nullopt;
    return *completion_ - arrivalTime_ - totalCpuTime() - totalIoTime();
}

}  // namespace sched
