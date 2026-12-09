#include "scheduler/multilevel_queue.hpp"

#include <algorithm>

#include "common/errors.hpp"

namespace sched {

MultilevelQueueScheduler::MultilevelQueueScheduler(std::vector<Queue> queues, Config config)
    : queues_(std::move(queues)), config_(config) {
    if (queues_.empty()) throw InvalidOperation("multilevel queue needs at least one queue");
    for (std::size_t i = 0; i < queues_.size(); ++i) {
        if (!queues_[i].policy) throw InvalidOperation("queue '" + queues_[i].name + "' has no policy");
        for (const auto& cat : queues_[i].categories) {
            if (!routing_.emplace(cat, i).second) {
                throw InvalidOperation("category '" + cat + "' is assigned to two queues");
            }
        }
    }
    defaultQueue_ = config_.defaultQueue.value_or(queues_.size() - 1);
    if (defaultQueue_ >= queues_.size()) throw InvalidOperation("default queue index out of range");
}

std::string MultilevelQueueScheduler::name() const {
    std::string n = "MLQ[";
    for (std::size_t i = 0; i < queues_.size(); ++i) {
        if (i) n += " > ";
        n += queues_[i].name + ":" + queues_[i].policy->name();
    }
    return n + "]";
}

std::size_t MultilevelQueueScheduler::queueFor(const std::string& category) const {
    const auto it = routing_.find(category);
    return it == routing_.end() ? defaultQueue_ : it->second;
}

bool MultilevelQueueScheduler::isPreemptive() const {
    if (config_.preemptBetweenQueues && queues_.size() > 1) return true;
    return std::any_of(queues_.begin(), queues_.end(), [](const Queue& q) { return q.policy->isPreemptive(); });
}

void MultilevelQueueScheduler::enqueue(const ProcessView& p, ReadyReason why, SimTime now) {
    queues_[queueFor(p.category)].policy->enqueue(p, why, now);
}

std::optional<Pid> MultilevelQueueScheduler::pickNext(CoreId core, SimTime now) {
    for (auto& q : queues_) {
        if (!q.policy->empty()) return q.policy->pickNext(core, now);
    }
    return std::nullopt;
}

std::optional<Pid> MultilevelQueueScheduler::peekNext() const {
    for (const auto& q : queues_) {
        if (!q.policy->empty()) return q.policy->peekNext();
    }
    return std::nullopt;
}

bool MultilevelQueueScheduler::shouldPreempt(const ProcessView& running, const ProcessView& candidate) const {
    const std::size_t qr = queueFor(running.category);
    const std::size_t qc = queueFor(candidate.category);
    if (qc < qr) return config_.preemptBetweenQueues;
    if (qc == qr) return queues_[qc].policy->isPreemptive() && queues_[qc].policy->shouldPreempt(running, candidate);
    return false;
}

std::optional<SimTime> MultilevelQueueScheduler::timeSlice(const ProcessView& p) const {
    return queues_[queueFor(p.category)].policy->timeSlice(p);
}

void MultilevelQueueScheduler::onDispatched(const ProcessView& p, CoreId core, SimTime now) {
    queues_[queueFor(p.category)].policy->onDispatched(p, core, now);
}
void MultilevelQueueScheduler::onSliceExpired(const ProcessView& p, SimTime now) {
    queues_[queueFor(p.category)].policy->onSliceExpired(p, now);
}
void MultilevelQueueScheduler::onBlocked(const ProcessView& p, SimTime now) {
    queues_[queueFor(p.category)].policy->onBlocked(p, now);
}
void MultilevelQueueScheduler::onExit(Pid pid, SimTime now) {
    for (auto& q : queues_) q.policy->onExit(pid, now);  // child policies ignore unknown PIDs
}

std::optional<SimTime> MultilevelQueueScheduler::nextTimer(SimTime now) const {
    std::optional<SimTime> best;
    for (const auto& q : queues_) {
        if (const auto t = q.policy->nextTimer(now); t && (!best || *t < *best)) best = t;
    }
    return best;
}

std::vector<PriorityUpdate> MultilevelQueueScheduler::onTimer(SimTime now) {
    std::vector<PriorityUpdate> all;
    for (auto& q : queues_) {
        // Only children whose own timer is due now (nextTimer(now-1) == now).
        if (q.policy->nextTimer(now - 1) == now) {
            auto u = q.policy->onTimer(now);
            all.insert(all.end(), u.begin(), u.end());
        }
    }
    return all;
}

bool MultilevelQueueScheduler::remove(Pid pid) {
    for (auto& q : queues_) {
        if (q.policy->remove(pid)) return true;
    }
    return false;
}

bool MultilevelQueueScheduler::empty() const {
    return std::all_of(queues_.begin(), queues_.end(), [](const Queue& q) { return q.policy->empty(); });
}

std::size_t MultilevelQueueScheduler::size() const {
    std::size_t n = 0;
    for (const auto& q : queues_) n += q.policy->size();
    return n;
}

std::vector<Pid> MultilevelQueueScheduler::readyOrder() const {
    std::vector<Pid> out;
    for (const auto& q : queues_) {
        const auto o = q.policy->readyOrder();
        out.insert(out.end(), o.begin(), o.end());
    }
    return out;
}

}  // namespace sched
