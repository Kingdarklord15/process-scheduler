#pragma once

#include "scheduler/ready_set.hpp"
#include "scheduler/scheduler.hpp"

namespace sched {

/// Round Robin: circular FIFO ready queue with a fixed time quantum. A
/// process whose quantum expires goes to the back of the queue; if nothing
/// else is ready its slice is simply renewed (no switch, no preemption).
/// Same-instant rule (enforced by the engine): a process arriving at the
/// moment another's quantum expires is queued ahead of it.
class RoundRobinScheduler final : public IScheduler {
public:
    explicit RoundRobinScheduler(SimTime quantum);

    [[nodiscard]] std::string name() const override;
    [[nodiscard]] bool isPreemptive() const override { return false; }
    void enqueue(const ProcessView& p, ReadyReason why, SimTime now) override;
    std::optional<Pid> pickNext(CoreId core, SimTime now) override;
    [[nodiscard]] std::optional<Pid> peekNext() const override { return queue_.front(); }
    [[nodiscard]] std::optional<SimTime> timeSlice(const ProcessView& p) const override;
    bool remove(Pid pid) override { return queue_.erase(pid); }
    [[nodiscard]] bool empty() const override { return queue_.empty(); }
    [[nodiscard]] std::size_t size() const override { return queue_.size(); }
    [[nodiscard]] std::vector<Pid> readyOrder() const override { return queue_.order(); }
    [[nodiscard]] SimTime quantum() const noexcept { return quantum_; }

private:
    SimTime quantum_;
    ReadySet<int> queue_;
};

}  // namespace sched
