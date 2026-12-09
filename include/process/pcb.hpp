#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "common/types.hpp"
#include "process/burst.hpp"
#include "process/process_spec.hpp"
#include "process/process_state.hpp"

namespace sched {

/// Simulated register file saved and restored by the Dispatcher (Phase 5).
/// This is a model of dispatcher behaviour, not real hardware state.
struct CpuContext {
    std::uint64_t programCounter = 0;
    std::uint64_t stackPointer = 0;
    std::array<std::uint64_t, 8> registers{};

    friend bool operator==(const CpuContext&, const CpuContext&) = default;
};

/// Process Control Block: identity, state, burst progress and accounting for
/// one simulated process.
///
/// A copyable value type with no owning pointers. Not internally synchronized:
/// the owner (the single-threaded engine, or ProcessManager under its lock)
/// serializes access.
///
/// Time rule: every mutating call takes the current simulation time, which may
/// not be earlier than the process's arrival or its last state change
/// (`TimeOrderViolation`).
class ProcessControlBlock {
public:
    ProcessControlBlock(Pid pid, ProcessSpec spec);

    // ---- Identity (immutable) ---------------------------------------------
    [[nodiscard]] Pid pid() const noexcept { return pid_; }
    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    [[nodiscard]] SimTime arrivalTime() const noexcept { return arrivalTime_; }
    [[nodiscard]] Priority basePriority() const noexcept { return basePriority_; }
    [[nodiscard]] MemoryKb memoryRequirement() const noexcept { return memoryKb_; }
    [[nodiscard]] const BurstSequence& bursts() const noexcept { return bursts_; }
    [[nodiscard]] const std::string& category() const noexcept { return category_; }
    [[nodiscard]] std::uint64_t affinityMask() const noexcept { return affinity_; }
    [[nodiscard]] const std::vector<ResourceAction>& resourceScript() const noexcept { return script_; }
    [[nodiscard]] bool mayRunOn(CoreId core) const noexcept {
        return core >= 0 && core < 64 && ((affinity_ >> core) & 1U) != 0;
    }

    // ---- Family -------------------------------------------------------------
    [[nodiscard]] std::optional<Pid> parentPid() const noexcept { return parent_; }
    [[nodiscard]] const std::set<Pid>& children() const noexcept { return children_; }
    void addChild(Pid child);
    void removeChild(Pid child);
    void detachFromParent() noexcept { parent_.reset(); }

    // ---- State machine --------------------------------------------------------
    [[nodiscard]] ProcessState state() const noexcept { return state_; }
    [[nodiscard]] SimTime stateEnteredAt() const noexcept { return stateEnteredAt_; }

    /// Normal state change. `core` is required for READY->RUNNING and must be
    /// absent otherwise. RUNNING->TERMINATED (normal exit) is only allowed once
    /// every burst is complete; use `kill()` for any forced termination.
    void transitionTo(ProcessState to, SimTime now, std::optional<CoreId> core = std::nullopt);

    /// Forced termination from any non-terminated state (cascade kill,
    /// deadlock-recovery victim).
    void kill(SimTime now);

    [[nodiscard]] bool wasKilled() const noexcept { return killed_; }

    // ---- Burst progress -----------------------------------------------------
    [[nodiscard]] std::size_t currentBurstIndex() const noexcept { return burstIndex_; }
    [[nodiscard]] bool allBurstsComplete() const noexcept { return burstIndex_ >= bursts_.size(); }
    [[nodiscard]] bool onCpuBurst() const noexcept;
    [[nodiscard]] bool onIoBurst() const noexcept;
    /// Ticks left in the current burst (0 when all bursts are complete).
    [[nodiscard]] SimTime remainingInCurrentBurst() const noexcept { return remainingInBurst_; }
    [[nodiscard]] SimTime totalCpuTime() const noexcept { return bursts_.totalCpu(); }
    [[nodiscard]] SimTime totalIoTime() const noexcept { return bursts_.totalIo(); }
    [[nodiscard]] SimTime remainingCpuTime() const noexcept { return remainingCpu_; }
    [[nodiscard]] SimTime cpuTimeUsed() const noexcept { return totalCpuTime() - remainingCpu_; }

    /// Execute `ticks` of the current CPU burst. Requires RUNNING, a CPU
    /// burst, and 0 < ticks <= remaining. Returns true when this call finishes
    /// the CPU burst; the cursor then moves to the next (I/O) burst, or to
    /// "all complete" if it was the last.
    bool runFor(SimTime ticks);

    /// Finish the current I/O burst. Requires WAITING on an I/O burst and that
    /// the burst's full duration has elapsed since the process blocked.
    void completeIoBurst(SimTime now);

    // ---- Priority -----------------------------------------------------------
    [[nodiscard]] Priority effectivePriority() const noexcept { return effectivePriority_; }
    void setEffectivePriority(Priority p) noexcept { effectivePriority_ = p; }
    void resetEffectivePriority() noexcept { effectivePriority_ = basePriority_; }

    // ---- Core assignment ----------------------------------------------------
    [[nodiscard]] std::optional<CoreId> assignedCore() const noexcept { return assignedCore_; }
    [[nodiscard]] std::optional<CoreId> lastCore() const noexcept { return lastCore_; }

    // ---- Counters -----------------------------------------------------------
    [[nodiscard]] std::uint32_t dispatchCount() const noexcept { return dispatches_; }
    [[nodiscard]] std::uint32_t preemptionCount() const noexcept { return preemptions_; }
    [[nodiscard]] std::uint32_t migrationCount() const noexcept { return migrations_; }
    [[nodiscard]] std::uint32_t contextSwitchCount() const noexcept { return contextSwitches_; }
    void recordContextSwitch() noexcept { ++contextSwitches_; }

    // ---- Simulated CPU context ---------------------------------------------
    [[nodiscard]] const CpuContext& savedContext() const noexcept { return context_; }
    void saveContext(const CpuContext& ctx) noexcept { context_ = ctx; }

    // ---- Resources ------------------------------------------------------------
    [[nodiscard]] const std::map<ResourceId, std::int32_t>& heldResources() const noexcept { return held_; }
    [[nodiscard]] std::int32_t heldCount(ResourceId r) const;
    void recordAllocation(ResourceId r, std::int32_t count);
    void recordRelease(ResourceId r, std::int32_t count);
    /// Replace the holdings record (keeps the PCB in sync with the resource
    /// manager after grants, releases and preemption).
    void setHeldResources(std::map<ResourceId, std::int32_t> held) { held_ = std::move(held); }

    // ---- Timing / metrics -----------------------------------------------------
    [[nodiscard]] std::optional<SimTime> firstRunTime() const noexcept { return firstRun_; }
    [[nodiscard]] std::optional<SimTime> completionTime() const noexcept { return completion_; }
    /// Accumulated time in `s` over completed intervals (the current state's
    /// open interval is not included).
    [[nodiscard]] SimTime timeInState(ProcessState s) const noexcept;
    [[nodiscard]] SimTime readyQueueTime() const noexcept { return timeInState(ProcessState::Ready); }

    /// completion - arrival (only after normal or forced termination).
    [[nodiscard]] std::optional<SimTime> turnaroundTime() const noexcept;
    /// first run - arrival (once the process has run).
    [[nodiscard]] std::optional<SimTime> responseTime() const noexcept;
    /// turnaround - total CPU - total I/O (only for normal completion).
    [[nodiscard]] std::optional<SimTime> waitingTime() const noexcept;

private:
    struct ValidatedTag {};
    ProcessControlBlock(ValidatedTag, Pid pid, ProcessSpec spec);

    void checkTime(SimTime now, const char* op) const;
    void enterState(ProcessState to, SimTime now);
    void advanceBurstCursor() noexcept;

    // identity
    Pid pid_;
    std::string name_;
    SimTime arrivalTime_;
    Priority basePriority_;
    MemoryKb memoryKb_;
    BurstSequence bursts_;
    std::string category_;
    std::uint64_t affinity_;
    std::vector<ResourceAction> script_;
    std::optional<Pid> parent_;
    std::set<Pid> children_;

    // state
    ProcessState state_ = ProcessState::New;
    SimTime stateEnteredAt_;
    std::array<SimTime, kAllProcessStates.size()> timeInState_{};
    bool killed_ = false;

    // bursts
    std::size_t burstIndex_ = 0;
    SimTime remainingInBurst_;
    SimTime remainingCpu_;

    Priority effectivePriority_;
    std::optional<CoreId> assignedCore_;
    std::optional<CoreId> lastCore_;

    std::uint32_t dispatches_ = 0;
    std::uint32_t preemptions_ = 0;
    std::uint32_t migrations_ = 0;
    std::uint32_t contextSwitches_ = 0;

    CpuContext context_{};
    std::map<ResourceId, std::int32_t> held_;

    std::optional<SimTime> firstRun_;
    std::optional<SimTime> completion_;
};

}  // namespace sched
