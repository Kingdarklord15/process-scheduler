#include "scheduler/fcfs.hpp"

namespace sched {

void FcfsScheduler::enqueue(const ProcessView& p, ReadyReason /*why*/, SimTime /*now*/) {
    queue_.insert(p.pid, 0);
}

std::optional<Pid> FcfsScheduler::pickNext(CoreId /*core*/, SimTime /*now*/) {
    return queue_.popFront();
}

}  // namespace sched
