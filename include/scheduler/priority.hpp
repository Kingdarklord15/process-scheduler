#pragma once

#include <unordered_map>

#include "scheduler/ready_set.hpp"
#include "scheduler/scheduler.hpp"

namespace sched {

enum class PriorityDirection : std::uint8_t {
    LowerIsHigher,   ///< 0 is the most important (Unix nice, textbook default)
    HigherIsHigher,  ///< larger number is more important
};

/// Static-priority scheduling, preemptive or not, with optional aging.
///
/// Aging: every `agingInterval` ticks (at multiples of the interval), every
/// process that has waited in the ready queue for at least one full interval
/// improves by `agingStep`, never beyond `agingLimit`. The boost is forgotten
/// once the process runs (it re-enters with its base priority). The engine
/// mirrors aged priorities into the PCB's effective priority.
/// Ties: earlier entry into the ready queue.
class PriorityScheduler final : public IScheduler {
public:
    struct Config {
        bool preemptive = false;
        PriorityDirection direction = PriorityDirection::LowerIsHigher;
        SimTime agingInterval = 0;  ///< 0 disables aging
        Priority agingStep = 1;
        Priority agingLimit = 0;    ///< best priority aging may reach
    };

    explicit PriorityScheduler(Config config);

    [[nodiscard]] std::string name() const override;
    [[nodiscard]] bool isPreemptive() const override { return config_.preemptive; }
    void enqueue(const ProcessView& p, ReadyReason why, SimTime now) override;
    std::optional<Pid> pickNext(CoreId core, SimTime now) override;
    [[nodiscard]] std::optional<Pid> peekNext() const override { return ready_.front(); }
    [[nodiscard]] bool shouldPreempt(const ProcessView& running,
                                     const ProcessView& candidate) const override;
    [[nodiscard]] std::optional<SimTime> nextTimer(SimTime now) const override;
    std::vector<PriorityUpdate> onTimer(SimTime now) override;
    bool remove(Pid pid) override {
        lastAged_.erase(pid);
        return ready_.erase(pid);
    }
    [[nodiscard]] bool empty() const override { return ready_.empty(); }
    [[nodiscard]] std::size_t size() const override { return ready_.size(); }
    [[nodiscard]] std::vector<Pid> readyOrder() const override { return ready_.order(); }

    /// True if `a` is strictly more important than `b` under the direction.
    [[nodiscard]] bool higher(Priority a, Priority b) const noexcept;

private:
    /// Sort key: smaller = more important, whatever the direction.
    [[nodiscard]] Priority key(Priority p) const noexcept;
    [[nodiscard]] Priority fromKey(Priority k) const noexcept { return key(k); }

    Config config_;
    ReadySet<Priority> ready_;
    std::unordered_map<Pid, SimTime> lastAged_;  // when each ready process was last (re)aged
};

}  // namespace sched
