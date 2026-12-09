#include "scheduler/round_robin.hpp"

#include "common/errors.hpp"

namespace sched {

RoundRobinScheduler::RoundRobinScheduler(SimTime quantum) : quantum_(quantum) {
    if (quantum_ <= 0) throw InvalidOperation("Round Robin quantum must be > 0");
}

std::string RoundRobinScheduler::name() const { return "RR(q=" + std::to_string(quantum_) + ")"; }

void RoundRobinScheduler::enqueue(const ProcessView& p, ReadyReason /*why*/, SimTime /*now*/) {
    queue_.insert(p.pid, 0);
}

std::optional<Pid> RoundRobinScheduler::pickNext(CoreId /*core*/, SimTime /*now*/) {
    return queue_.popFront();
}

std::optional<SimTime> RoundRobinScheduler::timeSlice(const ProcessView& /*p*/) const {
    return quantum_;
}

}  // namespace sched
