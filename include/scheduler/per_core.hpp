#pragma once

#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

#include "scheduler/scheduler.hpp"

namespace sched {

/// Per-core ready queues: one instance of a child policy per core.
///
/// Placement: a new process goes to the least-loaded core its affinity
/// allows (load = queued + running, ties: lowest core id). A process that
/// becomes ready again returns to the core it last ran on (cache affinity),
/// if allowed.
///
/// Work stealing (optional): an idle core with an empty queue takes the
/// process at the *back* of the longest queue whose affinity allows it.
/// Load balancing (optional): every `balanceInterval` ticks, processes move
/// from the longest queue to the shortest until lengths differ by at most 1
/// (only processes whose affinity allows the destination).
///
/// Each process is owned by the child instance it was last queued in, and
/// every callback goes to that owner. A policy that keeps per-process state
/// (MLFQ levels) treats a migrated process as new at its destination.
class PerCoreScheduler final : public IScheduler {
public:
    using Factory = std::function<std::unique_ptr<IScheduler>()>;
    struct Config {
        int cores = 1;
        bool workStealing = true;
        SimTime balanceInterval = 0;  ///< 0 = no periodic balancing
    };

    PerCoreScheduler(Config config, const Factory& makeChild);

    [[nodiscard]] std::string name() const override;
    [[nodiscard]] bool isPreemptive() const override { return children_.front()->isPreemptive(); }
    void enqueue(const ProcessView& p, ReadyReason why, SimTime now) override;
    std::optional<Pid> pickNext(CoreId core, SimTime now) override;
    [[nodiscard]] std::optional<Pid> peekNext() const override;
    [[nodiscard]] bool shouldPreempt(const ProcessView& running, const ProcessView& candidate) const override;
    [[nodiscard]] std::optional<SimTime> timeSlice(const ProcessView& p) const override;
    void onDispatched(const ProcessView& p, CoreId core, SimTime now) override;
    void onSliceExpired(const ProcessView& p, SimTime now) override;
    void onBlocked(const ProcessView& p, SimTime now) override;
    void onExit(Pid pid, SimTime now) override;
    [[nodiscard]] std::optional<SimTime> nextTimer(SimTime now) const override;
    std::vector<PriorityUpdate> onTimer(SimTime now) override;
    bool remove(Pid pid) override;
    [[nodiscard]] bool perCoreQueues() const override { return true; }
    [[nodiscard]] bool supportsAffinity() const override { return true; }
    [[nodiscard]] std::optional<Pid> peekFor(CoreId core) const override;
    [[nodiscard]] bool hasWorkFor(CoreId core) const override;
    [[nodiscard]] bool empty() const override;
    [[nodiscard]] std::size_t size() const override;
    [[nodiscard]] std::vector<Pid> readyOrder() const override;

    [[nodiscard]] std::size_t queueLength(CoreId core) const { return child(core).size(); }
    [[nodiscard]] std::uint64_t steals() const noexcept { return steals_; }
    [[nodiscard]] std::uint64_t balanceMoves() const noexcept { return balanceMoves_; }

private:
    [[nodiscard]] IScheduler& child(CoreId c) { return *children_.at(static_cast<std::size_t>(c)); }
    [[nodiscard]] const IScheduler& child(CoreId c) const { return *children_.at(static_cast<std::size_t>(c)); }
    [[nodiscard]] std::size_t load(CoreId c) const;
    [[nodiscard]] CoreId leastLoaded(const ProcessView& p) const;
    void place(const ProcessView& p, CoreId c, ReadyReason why, SimTime now);
    /// Move the back-most process of `from` that may run on `to`; false if none.
    bool migrate(CoreId from, CoreId to, SimTime now);
    void leftCore(Pid pid);

    Config config_;
    std::vector<std::unique_ptr<IScheduler>> children_;
    std::unordered_map<Pid, CoreId> owner_;       ///< child that owns each live process
    std::unordered_map<Pid, ProcessView> views_;  ///< views of queued processes (for migration)
    std::unordered_map<Pid, CoreId> lastCore_;
    std::vector<std::optional<Pid>> running_;     ///< per core
    std::uint64_t steals_ = 0;
    std::uint64_t balanceMoves_ = 0;
};

}  // namespace sched
