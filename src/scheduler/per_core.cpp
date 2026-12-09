#include "scheduler/per_core.hpp"

#include <algorithm>

#include "common/errors.hpp"

namespace sched {

PerCoreScheduler::PerCoreScheduler(Config config, const Factory& makeChild) : config_(config) {
    if (config_.cores < 1 || config_.cores > 64) throw InvalidOperation("per-core scheduler needs 1..64 cores");
    if (config_.balanceInterval < 0) throw InvalidOperation("balance interval must be >= 0");
    for (int i = 0; i < config_.cores; ++i) {
        children_.push_back(makeChild());
        if (!children_.back()) throw InvalidOperation("child policy factory returned null");
        if (children_.back()->perCoreQueues()) throw InvalidOperation("per-core schedulers cannot be nested");
    }
    running_.resize(static_cast<std::size_t>(config_.cores));
}

std::string PerCoreScheduler::name() const {
    std::string n = "PerCore[" + children_.front()->name();
    if (config_.workStealing) n += ", steal";
    if (config_.balanceInterval) n += ", balance=" + std::to_string(config_.balanceInterval);
    return n + "]";
}

std::size_t PerCoreScheduler::load(CoreId c) const {
    return child(c).size() + (running_[static_cast<std::size_t>(c)] ? 1 : 0);
}

CoreId PerCoreScheduler::leastLoaded(const ProcessView& p) const {
    std::optional<CoreId> best;
    for (CoreId c = 0; c < config_.cores; ++c) {
        if (!p.mayRunOn(c)) continue;
        if (!best || load(c) < load(*best)) best = c;
    }
    if (!best) throw InvalidOperation("PID " + std::to_string(p.pid) + " may not run on any core");
    return *best;
}

void PerCoreScheduler::leftCore(Pid pid) {
    for (auto& r : running_) {
        if (r == pid) r.reset();
    }
}

void PerCoreScheduler::place(const ProcessView& p, CoreId c, ReadyReason why, SimTime now) {
    owner_[p.pid] = c;
    views_[p.pid] = p;
    child(c).enqueue(p, why, now);
}

void PerCoreScheduler::enqueue(const ProcessView& p, ReadyReason why, SimTime now) {
    leftCore(p.pid);
    CoreId target;
    const auto last = lastCore_.find(p.pid);
    if (why != ReadyReason::Arrival && last != lastCore_.end() && p.mayRunOn(last->second)) {
        target = last->second;
    } else {
        target = leastLoaded(p);
    }
    // A process returning to a different instance than its owner migrates.
    if (const auto o = owner_.find(p.pid); o != owner_.end() && o->second != target) {
        child(o->second).onExit(p.pid, now);  // owner forgets it
        why = ReadyReason::Migrated;
    }
    place(p, target, why, now);
}

bool PerCoreScheduler::migrate(CoreId from, CoreId to, SimTime now) {
    const auto order = child(from).readyOrder();
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        const ProcessView v = views_.at(*it);
        if (!v.mayRunOn(to)) continue;
        child(from).remove(*it);
        place(v, to, ReadyReason::Migrated, now);
        return true;
    }
    return false;
}

std::optional<Pid> PerCoreScheduler::pickNext(CoreId core, SimTime now) {
    if (child(core).empty() && config_.workStealing) {
        // Steal from the longest other queue that has something we may run.
        std::vector<CoreId> victims;
        for (CoreId c = 0; c < config_.cores; ++c) {
            if (c != core && !child(c).empty()) victims.push_back(c);
        }
        std::stable_sort(victims.begin(), victims.end(),
                         [&](CoreId a, CoreId b) { return child(a).size() > child(b).size(); });
        for (CoreId v : victims) {
            if (migrate(v, core, now)) {
                ++steals_;
                break;
            }
        }
    }
    auto pid = child(core).pickNext(core, now);
    if (pid) views_.erase(*pid);
    return pid;
}

std::optional<Pid> PerCoreScheduler::peekNext() const {
    for (const auto& c : children_) {
        if (!c->empty()) return c->peekNext();
    }
    return std::nullopt;
}

std::optional<Pid> PerCoreScheduler::peekFor(CoreId core) const { return child(core).peekNext(); }

bool PerCoreScheduler::hasWorkFor(CoreId core) const { return !child(core).empty(); }

bool PerCoreScheduler::shouldPreempt(const ProcessView& running, const ProcessView& candidate) const {
    return child(owner_.at(running.pid)).shouldPreempt(running, candidate);
}

std::optional<SimTime> PerCoreScheduler::timeSlice(const ProcessView& p) const {
    return child(owner_.at(p.pid)).timeSlice(p);
}

void PerCoreScheduler::onDispatched(const ProcessView& p, CoreId core, SimTime now) {
    running_[static_cast<std::size_t>(core)] = p.pid;
    lastCore_[p.pid] = core;
    child(owner_.at(p.pid)).onDispatched(p, core, now);
}

void PerCoreScheduler::onSliceExpired(const ProcessView& p, SimTime now) {
    child(owner_.at(p.pid)).onSliceExpired(p, now);
}

void PerCoreScheduler::onBlocked(const ProcessView& p, SimTime now) {
    leftCore(p.pid);
    child(owner_.at(p.pid)).onBlocked(p, now);
}

void PerCoreScheduler::onExit(Pid pid, SimTime now) {
    leftCore(pid);
    if (const auto o = owner_.find(pid); o != owner_.end()) {
        child(o->second).onExit(pid, now);
        owner_.erase(o);
    }
    lastCore_.erase(pid);
    views_.erase(pid);
}

bool PerCoreScheduler::remove(Pid pid) {
    const auto o = owner_.find(pid);
    if (o == owner_.end() || !child(o->second).remove(pid)) return false;
    owner_.erase(o);
    views_.erase(pid);
    return true;
}

std::optional<SimTime> PerCoreScheduler::nextTimer(SimTime now) const {
    std::optional<SimTime> best;
    for (const auto& c : children_) {
        if (const auto t = c->nextTimer(now); t && (!best || *t < *best)) best = t;
    }
    if (config_.balanceInterval > 0 && !empty()) {
        const SimTime b = (now / config_.balanceInterval + 1) * config_.balanceInterval;
        if (!best || b < *best) best = b;
    }
    return best;
}

std::vector<PriorityUpdate> PerCoreScheduler::onTimer(SimTime now) {
    std::vector<PriorityUpdate> all;
    for (auto& c : children_) {
        if (c->nextTimer(now - 1) == now) {
            auto u = c->onTimer(now);
            all.insert(all.end(), u.begin(), u.end());
        }
    }
    if (config_.balanceInterval > 0 && now % config_.balanceInterval == 0) {
        for (;;) {
            CoreId longest = 0, shortest = 0;
            for (CoreId c = 1; c < config_.cores; ++c) {
                if (child(c).size() > child(longest).size()) longest = c;
                if (child(c).size() < child(shortest).size()) shortest = c;
            }
            if (child(longest).size() <= child(shortest).size() + 1) break;
            if (!migrate(longest, shortest, now)) break;  // affinity prevents it
            ++balanceMoves_;
        }
    }
    return all;
}

bool PerCoreScheduler::empty() const {
    return std::all_of(children_.begin(), children_.end(), [](const auto& c) { return c->empty(); });
}

std::size_t PerCoreScheduler::size() const {
    std::size_t n = 0;
    for (const auto& c : children_) n += c->size();
    return n;
}

std::vector<Pid> PerCoreScheduler::readyOrder() const {
    std::vector<Pid> out;
    for (const auto& c : children_) {
        const auto o = c->readyOrder();
        out.insert(out.end(), o.begin(), o.end());
    }
    return out;
}

}  // namespace sched
