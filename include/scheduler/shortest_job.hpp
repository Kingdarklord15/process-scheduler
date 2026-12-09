#pragma once

#include "scheduler/ready_set.hpp"
#include "scheduler/scheduler.hpp"

namespace sched {

/// Shortest Job First (non-preemptive) and Shortest Remaining Time First
/// (preemptive). Both rank by the remaining length of the *current CPU
/// burst* (for SJF, which never preempts, that is the whole next burst).
/// Ties: earlier entry into the ready queue, i.e. FCFS among equals.
/// SRTF preempts only when the candidate is strictly shorter.
class ShortestJobScheduler final : public IScheduler {
public:
    explicit ShortestJobScheduler(bool preemptive) : preemptive_(preemptive) {}

    [[nodiscard]] std::string name() const override { return preemptive_ ? "SRTF" : "SJF"; }
    [[nodiscard]] bool isPreemptive() const override { return preemptive_; }
    void enqueue(const ProcessView& p, ReadyReason why, SimTime now) override;
    std::optional<Pid> pickNext(CoreId core, SimTime now) override;
    [[nodiscard]] std::optional<Pid> peekNext() const override { return ready_.front(); }
    [[nodiscard]] bool shouldPreempt(const ProcessView& running,
                                     const ProcessView& candidate) const override;
    bool remove(Pid pid) override { return ready_.erase(pid); }
    [[nodiscard]] bool empty() const override { return ready_.empty(); }
    [[nodiscard]] std::size_t size() const override { return ready_.size(); }
    [[nodiscard]] std::vector<Pid> readyOrder() const override { return ready_.order(); }

private:
    bool preemptive_;
    ReadySet<SimTime> ready_;
};

}  // namespace sched
