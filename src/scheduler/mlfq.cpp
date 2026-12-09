#include "scheduler/mlfq.hpp"

#include <algorithm>

#include "common/errors.hpp"

namespace sched {

MlfqScheduler::MlfqScheduler(Config config) : config_(std::move(config)) {
    if (config_.quanta.empty()) throw InvalidOperation("MLFQ needs at least one quantum");
    for (SimTime q : config_.quanta) {
        if (q <= 0) throw InvalidOperation("MLFQ quanta must be > 0");
    }
    if (config_.boostInterval < 0 || config_.agingThreshold < 0) {
        throw InvalidOperation("MLFQ boost interval and aging threshold must be >= 0");
    }
    queues_.resize(config_.quanta.size() + (config_.lastLevelFcfs ? 1 : 0));
}

std::string MlfqScheduler::name() const {
    std::string n = "MLFQ(q=";
    for (std::size_t i = 0; i < config_.quanta.size(); ++i) {
        if (i) n += "/";
        n += std::to_string(config_.quanta[i]);
    }
    if (config_.lastLevelFcfs) n += "/FCFS";
    if (config_.boostInterval) n += ", boost=" + std::to_string(config_.boostInterval);
    if (config_.agingThreshold) n += ", aging=" + std::to_string(config_.agingThreshold);
    return n + ")";
}

std::optional<SimTime> MlfqScheduler::quantum(std::size_t level) const {
    if (level < config_.quanta.size()) return config_.quanta[level];
    return std::nullopt;  // FCFS bottom level
}

std::size_t MlfqScheduler::levelOf(Pid pid) const { return state_.at(pid).level; }

void MlfqScheduler::demote(State& s) {
    if (s.level + 1 < queues_.size()) {
        ++s.level;
        ++demotions_;
    }
    s.used = 0;
}

void MlfqScheduler::account(State& s, SimTime now) {
    if (s.runningSince) {
        s.used += now - *s.runningSince;
        s.runningSince.reset();
    }
    if (const auto q = quantum(s.level); q && s.used >= *q) demote(s);
}

void MlfqScheduler::insertReady(Pid pid, State& s, SimTime now) {
    s.readySince = now;
    queues_[s.level].insert(pid, 0);
    if (config_.agingThreshold > 0 && s.level > 0) agingDeadlines_.emplace(now + config_.agingThreshold, pid);
}

void MlfqScheduler::removeReady(Pid pid, const State& s) {
    queues_[s.level].erase(pid);
    if (config_.agingThreshold > 0 && s.level > 0) {
        agingDeadlines_.erase({s.readySince + config_.agingThreshold, pid});
    }
}

void MlfqScheduler::enqueue(const ProcessView& p, ReadyReason why, SimTime now) {
    State& s = state_[p.pid];
    switch (why) {
        case ReadyReason::Arrival:
            s = State{};
            break;
        case ReadyReason::Preempted:
            account(s, now);
            break;
        case ReadyReason::SliceExpired:  // already demoted in onSliceExpired
        case ReadyReason::IoCompletion:  // keeps level and used allotment
        case ReadyReason::Migrated:      // new instance: starts at level 0 (see docs)
        case ReadyReason::Unblocked:
        case ReadyReason::PriorityChanged:
            s.runningSince.reset();
            break;
    }
    insertReady(p.pid, s, now);
}

std::optional<Pid> MlfqScheduler::pickNext(CoreId /*core*/, SimTime /*now*/) {
    for (auto& q : queues_) {
        if (q.empty()) continue;
        const Pid pid = *q.front();
        removeReady(pid, state_.at(pid));
        return pid;
    }
    return std::nullopt;
}

std::optional<Pid> MlfqScheduler::peekNext() const {
    for (const auto& q : queues_) {
        if (!q.empty()) return q.front();
    }
    return std::nullopt;
}

bool MlfqScheduler::shouldPreempt(const ProcessView& running, const ProcessView& candidate) const {
    return state_.at(candidate.pid).level < state_.at(running.pid).level;
}

std::optional<SimTime> MlfqScheduler::timeSlice(const ProcessView& p) const {
    const State& s = state_.at(p.pid);
    const auto q = quantum(s.level);
    if (!q) return std::nullopt;
    return *q - s.used;  // remaining allotment, always > 0
}

void MlfqScheduler::onDispatched(const ProcessView& p, CoreId /*core*/, SimTime now) {
    state_.at(p.pid).runningSince = now;
}

void MlfqScheduler::onSliceExpired(const ProcessView& p, SimTime now) {
    State& s = state_.at(p.pid);
    // Normally the full allotment is used here and the process is demoted.
    // (After a boost the engine's slice may be longer than the new
    // allotment's remainder; account() only demotes when it is exhausted.)
    account(s, now);
    s.runningSince = now;  // if the slice is renewed, the new allotment starts now
}

void MlfqScheduler::onBlocked(const ProcessView& p, SimTime now) { account(state_.at(p.pid), now); }

void MlfqScheduler::onExit(Pid pid, SimTime /*now*/) { state_.erase(pid); }

std::optional<SimTime> MlfqScheduler::nextTimer(SimTime now) const {
    std::optional<SimTime> t;
    if (config_.boostInterval > 0 && !state_.empty()) {
        t = (now / config_.boostInterval + 1) * config_.boostInterval;
    }
    if (!agingDeadlines_.empty()) {
        const SimTime d = std::max(agingDeadlines_.begin()->first, now + 1);
        if (!t || d < *t) t = d;
    }
    return t;
}

std::vector<PriorityUpdate> MlfqScheduler::onTimer(SimTime now) {
    if (config_.boostInterval > 0 && now % config_.boostInterval == 0 && !state_.empty()) {
        // Move every ready process to level 0, keeping their relative order
        // (higher levels first, FIFO within a level).
        std::vector<Pid> order;
        for (const auto& q : queues_) {
            const auto o = q.order();
            order.insert(order.end(), o.begin(), o.end());
        }
        for (Pid pid : order) removeReady(pid, state_.at(pid));
        for (auto& [pid, s] : state_) {
            s.level = 0;
            s.used = 0;
            if (s.runningSince) s.runningSince = now;  // running processes get a fresh allotment
        }
        for (Pid pid : order) insertReady(pid, state_.at(pid), now);
        ++boosts_;
    }
    while (!agingDeadlines_.empty() && agingDeadlines_.begin()->first <= now) {
        const Pid pid = agingDeadlines_.begin()->second;
        State& s = state_.at(pid);
        removeReady(pid, s);
        --s.level;
        s.used = 0;
        ++promotions_;
        insertReady(pid, s, now);
    }
    return {};
}

bool MlfqScheduler::remove(Pid pid) {
    const auto it = state_.find(pid);
    if (it == state_.end() || !queues_[it->second.level].contains(pid)) return false;
    removeReady(pid, it->second);
    state_.erase(it);
    return true;
}

bool MlfqScheduler::empty() const {
    return std::all_of(queues_.begin(), queues_.end(), [](const auto& q) { return q.empty(); });
}

std::size_t MlfqScheduler::size() const {
    std::size_t n = 0;
    for (const auto& q : queues_) n += q.size();
    return n;
}

std::vector<Pid> MlfqScheduler::readyOrder() const {
    std::vector<Pid> out;
    for (const auto& q : queues_) {
        const auto o = q.order();
        out.insert(out.end(), o.begin(), o.end());
    }
    return out;
}

}  // namespace sched
