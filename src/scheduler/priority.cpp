#include "scheduler/priority.hpp"

#include "common/errors.hpp"

namespace sched {

PriorityScheduler::PriorityScheduler(Config config) : config_(config) {
    if (config_.agingInterval < 0) throw InvalidOperation("aging interval must be >= 0");
    if (config_.agingInterval > 0 && config_.agingStep <= 0) {
        throw InvalidOperation("aging step must be > 0");
    }
}

std::string PriorityScheduler::name() const {
    std::string n = config_.preemptive ? "Priority(preemptive" : "Priority(non-preemptive";
    if (config_.agingInterval > 0) n += ", aging=" + std::to_string(config_.agingInterval);
    return n + ")";
}

Priority PriorityScheduler::key(Priority p) const noexcept {
    return config_.direction == PriorityDirection::LowerIsHigher ? p : -p;
}

bool PriorityScheduler::higher(Priority a, Priority b) const noexcept { return key(a) < key(b); }

void PriorityScheduler::enqueue(const ProcessView& p, ReadyReason /*why*/, SimTime now) {
    ready_.insert(p.pid, key(p.priority));
    lastAged_[p.pid] = now;
}

std::optional<Pid> PriorityScheduler::pickNext(CoreId /*core*/, SimTime /*now*/) {
    auto pid = ready_.popFront();
    if (pid) lastAged_.erase(*pid);
    return pid;
}

bool PriorityScheduler::shouldPreempt(const ProcessView& running,
                                      const ProcessView& candidate) const {
    return config_.preemptive && higher(candidate.priority, running.priority);
}

std::optional<SimTime> PriorityScheduler::nextTimer(SimTime now) const {
    if (config_.agingInterval == 0 || ready_.empty()) return std::nullopt;
    return (now / config_.agingInterval + 1) * config_.agingInterval;
}

std::vector<PriorityUpdate> PriorityScheduler::onTimer(SimTime now) {
    std::vector<PriorityUpdate> updates;
    if (config_.agingInterval == 0) return updates;
    const Priority limitKey = key(config_.agingLimit);
    std::vector<std::pair<Pid, Priority>> rekeys;
    ready_.forEach([&](Pid pid, Priority k) {
        if (now - lastAged_.at(pid) < config_.agingInterval) return;
        if (k <= limitKey) return;  // already at the best allowed priority
        const Priority nk = std::max(limitKey, k - config_.agingStep);
        rekeys.emplace_back(pid, nk);
    });
    for (const auto& [pid, nk] : rekeys) {
        ready_.rekey(pid, nk);
        lastAged_[pid] = now;
        updates.push_back({pid, fromKey(nk)});
    }
    return updates;
}

}  // namespace sched
