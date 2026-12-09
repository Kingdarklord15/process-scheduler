#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/types.hpp"

namespace sched {

/// Read-only projection of a PCB handed to scheduling policies, so a policy
/// can rank processes but cannot change their state.
struct ProcessView {
    Pid pid = 0;
    SimTime arrivalTime = 0;
    Priority priority = 0;      ///< effective priority (after aging/inheritance)
    Priority basePriority = 0;  ///< priority from the process spec
    SimTime burstRemaining = 0; ///< ticks left in the current CPU burst
    SimTime burstLength = 0;    ///< full length of the current CPU burst
    SimTime remainingCpu = 0;   ///< CPU ticks left over all remaining bursts
    std::size_t burstIndex = 0;
    /// Points into the PCB, which outlives every view (PCBs are never erased).
    std::string_view category;
    std::uint64_t affinity = ~std::uint64_t{0};  ///< bit i = may run on core i

    [[nodiscard]] bool mayRunOn(CoreId core) const noexcept {
        return core >= 0 && core < 64 && ((affinity >> core) & 1U) != 0;
    }
};

/// Why a process is being placed in the ready set.
enum class ReadyReason : std::uint8_t {
    Arrival,       ///< newly admitted
    IoCompletion,  ///< returned from an I/O burst
    Preempted,     ///< a better process took its core
    SliceExpired,  ///< its time slice ran out
    Migrated,         ///< moved between per-core queues (stealing / balancing)
    Unblocked,        ///< a resource it waited for was granted
    PriorityChanged,  ///< re-queued because its effective priority changed (inheritance)
};

/// A priority change a policy asks the engine to mirror into a PCB
/// (aging), so reports show the effective priority that was used.
struct PriorityUpdate {
    Pid pid;
    Priority newPriority;
};

/// Common interface of every CPU scheduling policy.
///
/// The engine tells the policy what happened; the policy answers who runs
/// next, whether to preempt and how long a slice is. A policy only owns its
/// own ready structures. It never changes process state directly, which is
/// why every policy runs on the identical engine and comparisons are fair.
///
/// Contract with the engine:
///  - `enqueue` is called exactly once each time a process becomes READY.
///  - `pickNext` removes the returned process from the ready set.
///  - Callbacks for one process arrive in life-cycle order.
class IScheduler {
public:
    virtual ~IScheduler() = default;

    [[nodiscard]] virtual std::string name() const = 0;

    /// True if a newly ready process may take a core from a running one.
    [[nodiscard]] virtual bool isPreemptive() const = 0;

    virtual void enqueue(const ProcessView& p, ReadyReason why, SimTime now) = 0;

    /// Choose and remove the next process for `core`.
    virtual std::optional<Pid> pickNext(CoreId core, SimTime now) = 0;

    /// The process `pickNext` would return, without removing it.
    [[nodiscard]] virtual std::optional<Pid> peekNext() const = 0;

    /// For preemptive policies: should `candidate` (ready) take the core of
    /// `running`? Must be a strict ordering (never true both ways).
    [[nodiscard]] virtual bool shouldPreempt(const ProcessView& running,
                                             const ProcessView& candidate) const {
        (void)running;
        (void)candidate;
        return false;
    }

    /// Time slice for a process about to run (nullopt = until its burst ends).
    [[nodiscard]] virtual std::optional<SimTime> timeSlice(const ProcessView& p) const {
        (void)p;
        return std::nullopt;
    }

    /// The process has started running on `core` (after any context switch).
    virtual void onDispatched(const ProcessView& p, CoreId core, SimTime now) {
        (void)p; (void)core; (void)now;
    }
    /// Its slice ran out. Called before the engine decides whether to requeue
    /// it (other work waiting) or renew its slice (nothing else ready).
    virtual void onSliceExpired(const ProcessView& p, SimTime now) { (void)p; (void)now; }
    /// It finished a CPU burst and blocked for I/O.
    virtual void onBlocked(const ProcessView& p, SimTime now) { (void)p; (void)now; }
    /// It terminated.
    virtual void onExit(Pid pid, SimTime now) { (void)pid; (void)now; }

    /// Next time the policy needs a timer callback (aging, priority boost),
    /// strictly after `now`; nullopt if none.
    [[nodiscard]] virtual std::optional<SimTime> nextTimer(SimTime now) const {
        (void)now;
        return std::nullopt;
    }
    /// Timer callback. Returns priority changes for the engine to mirror.
    virtual std::vector<PriorityUpdate> onTimer(SimTime now) {
        (void)now;
        return {};
    }

    /// Remove a ready process without running it (migration between
    /// per-core queues). Returns false if it is not in this ready set.
    virtual bool remove(Pid pid) = 0;

    // ---- Multi-core hooks (defaults describe one global ready queue) ----------
    /// True if the policy keeps a separate ready queue per core; the engine
    /// then makes preemption decisions per core using `peekFor`.
    [[nodiscard]] virtual bool perCoreQueues() const { return false; }
    /// True if the policy honours `ProcessView::affinity`. The engine refuses
    /// restricted affinity masks with policies that do not.
    [[nodiscard]] virtual bool supportsAffinity() const { return false; }
    /// The process `pickNext(core)` would return.
    [[nodiscard]] virtual std::optional<Pid> peekFor(CoreId core) const {
        (void)core;
        return peekNext();
    }
    /// Whether anything is waiting that `core` would run next (used to decide
    /// between rotating and renewing an expired slice).
    [[nodiscard]] virtual bool hasWorkFor(CoreId core) const {
        (void)core;
        return !empty();
    }

    [[nodiscard]] virtual bool empty() const = 0;
    [[nodiscard]] virtual std::size_t size() const = 0;

    /// Ready processes in the order the policy would run them (for display).
    [[nodiscard]] virtual std::vector<Pid> readyOrder() const = 0;
};

}  // namespace sched
