#pragma once

#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

#include "scheduler/ready_set.hpp"
#include "scheduler/scheduler.hpp"

namespace sched {

/// Multilevel Feedback Queue (OSTEP-style rules).
///
///  1. Higher level runs first; within a level, round robin.
///  2. New processes enter level 0.
///  3. A process that uses up its *allotment* at a level (the level's quantum,
///     counted across bursts, so yielding just before the slice ends does not
///     game the scheduler) moves down one level.
///  4. Every `boostInterval` ticks all processes go back to level 0.
///  5. Aging: a process that has waited `agingThreshold` ticks in a ready
///     queue below level 0 moves up one level.
/// A process at a higher level preempts one running at a lower level. The
/// last level is FCFS when `lastLevelFcfs`, otherwise RR with the last quantum.
class MlfqScheduler final : public IScheduler {
public:
    struct Config {
        std::vector<SimTime> quanta{4, 8};
        bool lastLevelFcfs = true;
        SimTime boostInterval = 0;   ///< 0 = no periodic boost
        SimTime agingThreshold = 0;  ///< 0 = no aging
    };

    explicit MlfqScheduler(Config config);

    [[nodiscard]] std::string name() const override;
    [[nodiscard]] bool isPreemptive() const override { return true; }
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
    /// Removes the process and forgets its level (it is leaving this
    /// scheduler instance, e.g. migrating to another core's queue).
    bool remove(Pid pid) override;
    [[nodiscard]] bool empty() const override;
    [[nodiscard]] std::size_t size() const override;
    [[nodiscard]] std::vector<Pid> readyOrder() const override;

    [[nodiscard]] std::size_t levels() const noexcept { return queues_.size(); }
    /// Current level of a live process (throws if unknown).
    [[nodiscard]] std::size_t levelOf(Pid pid) const;
    [[nodiscard]] std::uint64_t boosts() const noexcept { return boosts_; }
    [[nodiscard]] std::uint64_t promotions() const noexcept { return promotions_; }
    [[nodiscard]] std::uint64_t demotions() const noexcept { return demotions_; }

private:
    struct State {
        std::size_t level = 0;
        SimTime used = 0;                  ///< allotment used at this level
        std::optional<SimTime> runningSince;
        SimTime readySince = 0;
    };

    [[nodiscard]] std::optional<SimTime> quantum(std::size_t level) const;
    void account(State& s, SimTime now);   ///< add run time since dispatch, demote if exhausted
    void demote(State& s);
    void insertReady(Pid pid, State& s, SimTime now);
    void removeReady(Pid pid, const State& s);

    Config config_;
    std::vector<ReadySet<int>> queues_;
    std::unordered_map<Pid, State> state_;
    std::set<std::pair<SimTime, Pid>> agingDeadlines_;  ///< ready processes below level 0
    std::uint64_t boosts_ = 0, promotions_ = 0, demotions_ = 0;
};

}  // namespace sched
