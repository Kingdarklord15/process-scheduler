#include "scheduler/shortest_job.hpp"

namespace sched {

void ShortestJobScheduler::enqueue(const ProcessView& p, ReadyReason /*why*/, SimTime /*now*/) {
    ready_.insert(p.pid, p.burstRemaining);
}

std::optional<Pid> ShortestJobScheduler::pickNext(CoreId /*core*/, SimTime /*now*/) {
    return ready_.popFront();
}

bool ShortestJobScheduler::shouldPreempt(const ProcessView& running,
                                         const ProcessView& candidate) const {
    return preemptive_ && candidate.burstRemaining < running.burstRemaining;
}

}  // namespace sched
