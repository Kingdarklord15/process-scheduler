#pragma once

#include "scheduler/ready_set.hpp"
#include "scheduler/scheduler.hpp"

namespace sched {

/// First Come First Serve: non-preemptive, FIFO by the time a process
/// entered the ready queue. Simultaneous arrivals are admitted in
/// (arrival, PID) order by the engine, so ties go to the lower PID.
class FcfsScheduler final : public IScheduler {
public:
    [[nodiscard]] std::string name() const override { return "FCFS"; }
    [[nodiscard]] bool isPreemptive() const override { return false; }
    void enqueue(const ProcessView& p, ReadyReason why, SimTime now) override;
    std::optional<Pid> pickNext(CoreId core, SimTime now) override;
    [[nodiscard]] std::optional<Pid> peekNext() const override { return queue_.front(); }
    bool remove(Pid pid) override { return queue_.erase(pid); }
    [[nodiscard]] bool empty() const override { return queue_.empty(); }
    [[nodiscard]] std::size_t size() const override { return queue_.size(); }
    [[nodiscard]] std::vector<Pid> readyOrder() const override { return queue_.order(); }

private:
    ReadySet<int> queue_;
};

}  // namespace sched
