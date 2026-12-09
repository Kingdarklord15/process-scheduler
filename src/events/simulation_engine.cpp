#include "events/simulation_engine.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <tuple>
#include <utility>

#include "common/errors.hpp"
#include "metrics/metrics.hpp"
#include "resources/deadlock.hpp"

namespace sched {

using Mode = CpuCore::Mode;

SimulationEngine::SimulationEngine(EngineConfig config, std::unique_ptr<IScheduler> policy)
    : config_(std::move(config)),
      policy_(std::move(policy)),
      pm_(ProcessManager::Config{config_.maxActiveProcesses, /*threadSafe=*/false}),
      dispatcher_(config_.contextSwitchCost, config_.chargeInitialDispatch),
      mem_(config_.memoryCapacity) {
    if (!policy_) throw InvalidOperation("a scheduling policy is required");
    if (config_.cores < 1) throw InvalidOperation("at least one core is required");
    if (config_.contextSwitchCost < 0) throw InvalidOperation("context switch cost must be >= 0");
    if (config_.starvationThreshold < 0) throw InvalidOperation("starvation threshold must be >= 0");
    cores_.resize(static_cast<std::size_t>(config_.cores));
    for (std::size_t i = 0; i < cores_.size(); ++i) cores_[i].id = static_cast<CoreId>(i);
    runStart_.assign(cores_.size(), 0);
    for (const auto& [name, count] : config_.resourceTypes) rm_.addType(name, count);
    if (config_.deadlockHandling == DeadlockHandling::Avoid) rm_.setAvoidance(ResourceManager::Avoidance::Banker);
}

Pid SimulationEngine::addProcess(ProcessSpec spec) {
    if (ran_) throw InvalidOperation("cannot add processes after run()");
    return pm_.create(std::move(spec));
}

ProcessView SimulationEngine::view(Pid pid) const {
    return pm_.inspect(pid, [](const ProcessControlBlock& p) {
        const bool cpu = p.onCpuBurst();
        return ProcessView{p.pid(),
                           p.arrivalTime(),
                           p.effectivePriority(),
                           p.basePriority(),
                           cpu ? p.remainingInCurrentBurst() : 0,
                           cpu ? p.bursts()[p.currentBurstIndex()].duration : 0,
                           p.remainingCpuTime(),
                           p.currentBurstIndex(),
                           p.category(),
                           p.affinityMask()};
    });
}

void SimulationEngine::log(SimTime t, LogEntry::Kind kind, Pid pid, std::optional<CoreId> core,
                           std::int64_t value) {
    if (config_.recordLog) log_.push_back(LogEntry{t, kind, pid, core, value});
}

bool SimulationEngine::better(Priority a, Priority b) const noexcept {
    return config_.priorityDirection == PriorityDirection::LowerIsHigher ? a < b : a > b;
}

// ---- Core state changes -------------------------------------------------------

void SimulationEngine::syncRunning(SimTime t) {
    for (CpuCore& c : cores_) {
        if (c.mode != Mode::Running) continue;
        const SimTime d = t - c.lastSync;
        if (d <= 0) continue;
        pm_.modify(*c.current, [d](ProcessControlBlock& p) { p.runFor(d); });
        c.busyTicks += d;
        c.lastSync = t;
    }
}

void SimulationEngine::scheduleCoreWakeup(const CpuCore& core, SimTime t, SimTime burstRemaining) {
    SimTime wake = t + burstRemaining;
    if (core.sliceEnd) wake = std::min(wake, *core.sliceEnd);
    if (const ResourceAction* a = nextAction(*core.current)) {
        const SimTime d = a->atCpu - cpuUsed(*core.current);
        if (d > 0) wake = std::min(wake, t + d);
    }
    events_.push(wake, EventKind::CoreWakeup, *core.current, core.id);
}

void SimulationEngine::startRunning(CpuCore& core, Pid pid, SimTime t) {
    pm_.modify(pid, [&](ProcessControlBlock& p) {
        Dispatcher::restore(p);
        p.transitionTo(ProcessState::Running, t, core.id);
    });
    const SimTime waited = t - readySince_.at(pid);
    SimTime& mx = maxReadyWait_[pid];
    mx = std::max(mx, waited);

    core.mode = Mode::Running;
    core.current = pid;
    core.lastPid = pid;
    core.modeSince = t;
    core.lastSync = t;
    runStart_[static_cast<std::size_t>(core.id)] = t;

    const ProcessView v = view(pid);
    const auto slice = policy_->timeSlice(v);
    if (slice && *slice <= 0) throw InvalidOperation(policy_->name() + " returned a non-positive slice");
    core.sliceEnd = slice ? std::optional<SimTime>(t + *slice) : std::nullopt;
    policy_->onDispatched(v, core.id, t);
    log(t, LogEntry::Kind::Dispatch, pid, core.id);
    if (runActions(core, t, false)) return;  // blocked on a resource at once
    scheduleCoreWakeup(core, t, v.burstRemaining);
}

void SimulationEngine::dispatch(CpuCore& core, Pid pid, SimTime t) {
    if (!pm_.inspect(pid, [&](const ProcessControlBlock& p) { return p.mayRunOn(core.id); })) {
        throw InvalidOperation(policy_->name() + " dispatched PID " + std::to_string(pid) +
                               " onto core " + std::to_string(core.id) + " outside its affinity");
    }
    if (!dispatcher_.isSwitch(core, pid)) {
        startRunning(core, pid, t);
        return;
    }
    pm_.modify(pid, [](ProcessControlBlock& p) { p.recordContextSwitch(); });
    const SimTime cost = dispatcher_.switchCost();
    if (cost == 0) {
        log(t, LogEntry::Kind::SwitchStart, pid, core.id, 0);
        startRunning(core, pid, t);
        return;
    }
    core.mode = Mode::Switching;
    core.current = pid;
    core.lastPid = pid;
    core.modeSince = t;
    core.switchEnd = t + cost;
    core.sliceEnd.reset();
    core.switchTicks += cost;
    switchOverhead_[pid] += cost;
    gantt_.push_back(GanttSlice{core.id, GanttSlice::Kind::Switch, pid, t, t + cost});
    events_.push(t + cost, EventKind::CoreWakeup, pid, core.id);
    log(t, LogEntry::Kind::SwitchStart, pid, core.id, cost);
}

void SimulationEngine::leaveCore(CpuCore& core, SimTime t) {
    const Pid pid = *core.current;
    const SimTime start = runStart_[static_cast<std::size_t>(core.id)];
    if (t > start) gantt_.push_back(GanttSlice{core.id, GanttSlice::Kind::Run, pid, start, t});
    const bool keepInherited = inheriting_.contains(pid);
    pm_.modify(pid, [keepInherited](ProcessControlBlock& p) {
        Dispatcher::save(p);
        // An aging boost lasts until the process has had the CPU. Dropping it
        // at dispatch instead would let a waiting process preempt it at once
        // (and vice versa): a livelock when switches cost time. An inherited
        // priority stays until the resource is released.
        if (!keepInherited) p.resetEffectivePriority();
    });
    core.mode = Mode::Idle;
    core.current.reset();
    core.sliceEnd.reset();
    core.modeSince = t;
}

bool SimulationEngine::finishBurst(CpuCore& core, SimTime t) {
    const Pid pid = *core.current;
    const CoreId id = core.id;
    leaveCore(core, t);
    const bool done = pm_.inspect(pid, [](const ProcessControlBlock& p) { return p.allBurstsComplete(); });
    if (done) {
        pm_.transition(pid, ProcessState::Terminated, t);
        policy_->onExit(pid, t);
        log(t, LogEntry::Kind::Exit, pid, id);
        releaseEverything(pid, t);
        return true;
    }
    const ProcessView v = view(pid);
    const SimTime io = pm_.inspect(pid, [](const ProcessControlBlock& p) { return p.remainingInCurrentBurst(); });
    pm_.transition(pid, ProcessState::Waiting, t);
    events_.push(t + io, EventKind::IoCompletion, pid);
    policy_->onBlocked(v, t);
    log(t, LogEntry::Kind::Block, pid, id, io);
    return false;
}

void SimulationEngine::makeReady(Pid pid, ReadyReason reason, SimTime t) {
    readySince_[pid] = t;
    policy_->enqueue(view(pid), reason, t);
}

void SimulationEngine::preemptCore(CpuCore& core, SimTime t, ReadyReason reason) {
    const Pid pid = *core.current;
    const CoreId id = core.id;
    leaveCore(core, t);
    pm_.transition(pid, ProcessState::Ready, t);
    makeReady(pid, reason, t);
    log(t, reason == ReadyReason::SliceExpired ? LogEntry::Kind::SliceExpired : LogEntry::Kind::Preempt,
        pid, id);
}

void SimulationEngine::handleSliceExpiry(CpuCore& core, SimTime t) {
    const Pid pid = *core.current;
    policy_->onSliceExpired(view(pid), t);
    if (policy_->hasWorkFor(core.id)) {
        preemptCore(core, t, ReadyReason::SliceExpired);
        return;
    }
    // Nothing else is ready: keep running, no switch, no preemption.
    const ProcessView v = view(pid);
    const auto slice = policy_->timeSlice(v);
    core.sliceEnd = slice ? std::optional<SimTime>(t + *slice) : std::nullopt;
    scheduleCoreWakeup(core, t, v.burstRemaining);
    log(t, LogEntry::Kind::SliceRenewed, pid, core.id);
}

void SimulationEngine::completeIo(Pid pid, SimTime t) {
    pm_.modify(pid, [t](ProcessControlBlock& p) {
        p.completeIoBurst(t);
        p.transitionTo(ProcessState::Ready, t);
    });
    makeReady(pid, ReadyReason::IoCompletion, t);
    log(t, LogEntry::Kind::IoComplete, pid);
}

bool SimulationEngine::admitNow(Pid pid, SimTime t) {
    const MemoryKb need = pm_.inspect(pid, [](const ProcessControlBlock& p) { return p.memoryRequirement(); });
    if (!mem_.fits(need)) return false;
    if (!pm_.admit(pid, t)) return false;
    mem_.allocate(pid, need);
    if (rm_.avoidance() == ResourceManager::Avoidance::Banker) {
        const auto script = pm_.inspect(pid, [](const ProcessControlBlock& p) { return p.resourceScript(); });
        rm_.declareMax(pid, maxClaim(script, rm_.typeCount()));
    }
    makeReady(pid, ReadyReason::Arrival, t);
    log(t, LogEntry::Kind::Arrival, pid);
    return true;
}

void SimulationEngine::tryAdmit(Pid pid, SimTime t) {
    if (!pendingAdmission_.empty() || !admitNow(pid, t)) {
        pendingAdmission_.push_back(pid);  // keep FIFO order among deferred arrivals
        log(t, LogEntry::Kind::AdmissionDeferred, pid);
    }
}

void SimulationEngine::retryPendingAdmissions(SimTime t) {
    while (!pendingAdmission_.empty() && admitNow(pendingAdmission_.front(), t)) {
        pendingAdmission_.pop_front();
    }
}

void SimulationEngine::dispatchIdleCores(SimTime t) {
    for (CpuCore& c : cores_) {
        // A process may block on a resource the moment it is dispatched,
        // leaving the core idle again: keep filling it until something runs.
        while (c.mode == Mode::Idle && !policy_->empty() && !stopped_) {
            const auto next = policy_->pickNext(c.id, t);
            if (!next) break;
            dispatch(c, *next, t);
        }
    }
}

void SimulationEngine::dispatchAndPreempt(SimTime t) {
    if (policy_->perCoreQueues()) {
        // Each core competes only with its own queue.
        dispatchIdleCores(t);
        if (!policy_->isPreemptive()) return;
        for (bool changed = true; changed;) {
            changed = false;
            for (CpuCore& c : cores_) {
                if (c.mode != Mode::Running) continue;
                const auto cand = policy_->peekFor(c.id);
                if (!cand || !policy_->shouldPreempt(view(*c.current), view(*cand))) continue;
                preemptCore(c, t, ReadyReason::Preempted);
                dispatchIdleCores(t);
                changed = true;
            }
        }
        return;
    }
    for (;;) {
        dispatchIdleCores(t);
        if (policy_->empty() || !policy_->isPreemptive()) return;

        const ProcessView cand = view(*policy_->peekNext());
        CpuCore* victim = nullptr;
        ProcessView victimView;
        for (CpuCore& c : cores_) {
            if (c.mode != Mode::Running) continue;  // switches are not interruptible
            ProcessView rv = view(*c.current);
            if (!policy_->shouldPreempt(rv, cand)) continue;
            // Prefer the least deserving running process (ties: lowest core id).
            if (!victim || policy_->shouldPreempt(rv, victimView)) {
                victim = &c;
                victimView = std::move(rv);
            }
        }
        if (!victim) return;
        preemptCore(*victim, t, ReadyReason::Preempted);
    }
}

// ---- Resources, deadlocks, priority inheritance ------------------------------------

const ResourceAction* SimulationEngine::nextAction(Pid pid) const {
    const auto& script = pm_.inspect(pid, [](const ProcessControlBlock& p) -> const std::vector<ResourceAction>* {
        return &p.resourceScript();
    });
    // The script is immutable for the PCB's lifetime and the table never
    // erases entries, so the pointer stays valid.
    const auto it = actionIdx_.find(pid);
    const std::size_t idx = it == actionIdx_.end() ? 0 : it->second;
    return idx < script->size() ? &(*script)[idx] : nullptr;
}

SimTime SimulationEngine::cpuUsed(Pid pid) const {
    return pm_.inspect(pid, [](const ProcessControlBlock& p) { return p.cpuTimeUsed(); });
}

void SimulationEngine::syncHeld(Pid pid) {
    std::map<ResourceId, std::int32_t> held;
    const ResourceVector a = rm_.allocationOf(pid);
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i] > 0) held[static_cast<ResourceId>(i)] = a[i];
    }
    pm_.modify(pid, [&held](ProcessControlBlock& p) { p.setHeldResources(held); });
}

void SimulationEngine::wakeGranted(const std::vector<Pid>& pids, SimTime t) {
    for (Pid pid : pids) {
        ++actionIdx_[pid];  // the acquire step it was waiting on is done
        resourceBlocked_.erase(pid);
        syncHeld(pid);
        pm_.transition(pid, ProcessState::Ready, t);
        makeReady(pid, ReadyReason::Unblocked, t);
        log(t, LogEntry::Kind::ResourceGranted, pid);
    }
}

void SimulationEngine::releaseEverything(Pid pid, SimTime t) {
    resourceBlocked_.erase(pid);
    const bool held = rm_.holdsAny(pid);
    const auto woken = rm_.releaseAll(pid);
    if (held) syncHeld(pid);
    mem_.release(pid);
    if (inheriting_.erase(pid)) {
        pm_.modify(pid, [](ProcessControlBlock& p) { p.resetEffectivePriority(); });
    }
    wakeGranted(woken, t);
    if (config_.priorityInheritance) recomputeInheritance(t);
}

bool SimulationEngine::runActions(CpuCore& core, SimTime t, bool atBurstEnd) {
    const Pid pid = *core.current;
    for (const ResourceAction* a = nextAction(pid); a && a->atCpu == cpuUsed(pid); a = nextAction(pid)) {
        if (a->kind == ResourceAction::Kind::Release) {
            const ResourceAction step = *a;
            ++actionIdx_[pid];
            const auto woken = rm_.release(pid, step.resource, step.count);
            syncHeld(pid);
            log(t, LogEntry::Kind::ResourceRelease, pid, core.id, step.resource);
            wakeGranted(woken, t);
            if (config_.priorityInheritance) recomputeInheritance(t);
            continue;
        }
        if (atBurstEnd) return false;  // acquires wait for the next CPU burst
        const ResourceAction step = *a;
        if (rm_.request(pid, step.resource, step.count) == ResourceManager::Outcome::Granted) {
            ++actionIdx_[pid];
            syncHeld(pid);
            log(t, LogEntry::Kind::ResourceAcquire, pid, core.id, step.resource);
            if (config_.priorityInheritance) recomputeInheritance(t);
            continue;
        }
        // Must wait: RUNNING -> WAITING until the request is granted.
        log(t, LogEntry::Kind::ResourceWait, pid, core.id, step.resource);
        const ProcessView v = view(pid);
        leaveCore(core, t);
        pm_.transition(pid, ProcessState::Waiting, t);
        resourceBlocked_.insert(pid);
        policy_->onBlocked(v, t);
        if (config_.priorityInheritance) recomputeInheritance(t);
        handleDeadlocks(t);
        return true;
    }
    return false;
}

Pid SimulationEngine::chooseVictim(const std::vector<Pid>& candidates, bool preferFewestPreemptions) const {
    // Least important first (direction-aware), then least CPU done (cheapest
    // to lose), then highest PID. For preemption, the process preempted least
    // often so far goes first, to avoid starving one victim.
    auto key = [&](Pid p) {
        const auto [prio, used] = pm_.inspect(p, [](const ProcessControlBlock& pcb) {
            return std::pair{pcb.basePriority(), pcb.cpuTimeUsed()};
        });
        const auto it = preemptedAsVictim_.find(p);
        const std::uint32_t times = preferFewestPreemptions && it != preemptedAsVictim_.end() ? it->second : 0;
        const Priority importance = config_.priorityDirection == PriorityDirection::LowerIsHigher ? -prio : prio;
        return std::tuple{times, importance, used, -p};
    };
    return *std::min_element(candidates.begin(), candidates.end(),
                             [&](Pid a, Pid b) { return key(a) < key(b); });
}

void SimulationEngine::killVictim(Pid pid, SimTime t) {
    log(t, LogEntry::Kind::Killed, pid);
    policy_->onExit(pid, t);
    pm_.terminate(pid, t, ChildPolicy::Orphan);
    releaseEverything(pid, t);
    retryPendingAdmissions(t);
}

void SimulationEngine::handleDeadlocks(SimTime t) {
    DetectionResult det = detectDeadlock(rm_.snapshot());
    if (!det.deadlocked) return;
    if (config_.deadlockHandling == DeadlockHandling::Avoid) {
        throw InvalidOperation("deadlock under Banker's avoidance (engine bug)");
    }
    DeadlockEvent ev;
    ev.time = t;
    ev.processes = det.processes;
    ev.cycles = det.cycles;
    ev.state = renderResourceState(rm_.snapshot());
    ev.circularWait = !det.cycles.empty();
    ev.noPreemption = config_.deadlockHandling != DeadlockHandling::Preempt;
    for (Pid p : det.processes) log(t, LogEntry::Kind::Deadlock, p);

    switch (config_.deadlockHandling) {
        case DeadlockHandling::Detect:
            ev.action = "stopped";
            stopped_ = true;
            break;
        case DeadlockHandling::Terminate:
            ev.action = "terminated victims";
            while (det.deadlocked) {
                const Pid victim = chooseVictim(det.processes, false);
                ev.victims.push_back(victim);
                killVictim(victim, t);
                det = detectDeadlock(rm_.snapshot());
            }
            break;
        case DeadlockHandling::Preempt:
            ev.action = "preempted resources";
            while (det.deadlocked) {
                const Pid victim = chooseVictim(det.processes, true);
                ev.victims.push_back(victim);
                ++preemptedAsVictim_[victim];
                const auto woken = rm_.preemptAll(victim);
                syncHeld(victim);
                log(t, LogEntry::Kind::ResourcePreempted, victim);
                wakeGranted(woken, t);
                if (config_.priorityInheritance) recomputeInheritance(t);
                det = detectDeadlock(rm_.snapshot());
            }
            break;
        case DeadlockHandling::Avoid:
            break;
    }
    deadlocks_.push_back(std::move(ev));
}

void SimulationEngine::changeEffectivePriority(Pid pid, Priority p, SimTime t, LogEntry::Kind kind) {
    const auto [state, current] = pm_.inspect(pid, [](const ProcessControlBlock& pcb) {
        return std::pair{pcb.state(), pcb.effectivePriority()};
    });
    if (current == p) return;
    pm_.modify(pid, [p](ProcessControlBlock& pcb) { pcb.setEffectivePriority(p); });
    log(t, kind, pid, std::nullopt, p);
    // A ready process must be re-ranked by the policy.
    if (state == ProcessState::Ready && policy_->remove(pid)) {
        policy_->enqueue(view(pid), ReadyReason::PriorityChanged, t);
    }
}

void SimulationEngine::recomputeInheritance(SimTime t) {
    // inherited[h] = best(base[h], inherited[w] for every w waiting on a
    // resource type h holds); iterate to a fixpoint so chains propagate.
    std::map<Pid, Priority> inherited;
    const ResourceState s = rm_.snapshot();
    auto base = [&](Pid p) { return pm_.inspect(p, [](const ProcessControlBlock& pcb) { return pcb.basePriority(); }); };
    for (const auto& [p, a] : s.allocation) inherited[p] = base(p);
    auto prioOf = [&](Pid p) {
        const auto it = inherited.find(p);
        return it != inherited.end() ? it->second : base(p);
    };
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto& [w, req] : s.request) {
            const Priority pw = prioOf(w);
            for (std::size_t r = 0; r < req.size(); ++r) {
                if (req[r] == 0) continue;
                for (const auto& [h, alloc] : s.allocation) {
                    if (h == w || alloc[r] == 0) continue;
                    if (better(pw, inherited[h])) {
                        inherited[h] = pw;
                        changed = true;
                    }
                }
            }
        }
    }
    // Restore processes that no longer inherit anything.
    for (auto it = inheriting_.begin(); it != inheriting_.end();) {
        const Pid p = *it;
        const auto inh = inherited.find(p);
        if (inh == inherited.end() || inh->second == base(p)) {
            it = inheriting_.erase(it);
            if (pm_.stateOf(p) != ProcessState::Terminated) {
                changeEffectivePriority(p, base(p), t, LogEntry::Kind::PriorityRestore);
            }
        } else {
            ++it;
        }
    }
    for (const auto& [p, prio] : inherited) {
        if (prio == base(p)) continue;
        inheriting_.insert(p);
        changeEffectivePriority(p, prio, t, LogEntry::Kind::PriorityInherit);
    }
}

// ---- Main loop -------------------------------------------------------------------

SimulationResult SimulationEngine::run() {
    if (ran_) throw InvalidOperation("run() may only be called once");
    ran_ = true;

    const std::uint64_t allCores =
        config_.cores >= 64 ? ~std::uint64_t{0} : ((std::uint64_t{1} << config_.cores) - 1);
    std::vector<std::pair<SimTime, Pid>> arrivals;
    for (const auto& p : pm_.snapshotAll()) {
        arrivals.emplace_back(p.arrivalTime(), p.pid());
        if ((p.affinityMask() & allCores) == 0) {
            throw InvalidOperation("process '" + p.name() + "' has no allowed core among " +
                                   std::to_string(config_.cores));
        }
        if ((p.affinityMask() & allCores) != allCores && !policy_->supportsAffinity()) {
            throw InvalidOperation(policy_->name() + " has one global queue and cannot honour the "
                                   "CPU affinity of '" + p.name() + "'; use PerCoreScheduler");
        }
        if (!mem_.unlimited() && p.memoryRequirement() > mem_.capacity()) {
            throw InvalidOperation("process '" + p.name() + "' needs more memory than the machine has");
        }
        (void)maxClaim(p.resourceScript(), rm_.typeCount());  // validates resource ids
    }
    std::sort(arrivals.begin(), arrivals.end());
    for (const auto& [at, pid] : arrivals) events_.push(at, EventKind::Arrival, pid);

    while (!events_.empty() && !stopped_) {
        const SimTime t = events_.nextTime();
        now_ = t;
        if (t > config_.timeLimit) {
            throw InvalidOperation("simulation exceeded time limit " + std::to_string(config_.timeLimit));
        }
        std::vector<Pid> ioDone;
        std::vector<Pid> arrived;
        bool timerFired = false;
        while (!events_.empty() && events_.nextTime() == t) {
            const Event e = events_.pop();
            switch (e.kind) {
                case EventKind::IoCompletion: ioDone.push_back(e.pid); break;
                case EventKind::Arrival:      arrived.push_back(e.pid); break;
                case EventKind::PolicyTimer:  timerFired = true; timers_.erase(t); break;
                case EventKind::CoreWakeup:   break;  // cores are inspected below
            }
        }

        syncRunning(t);  // 0

        // A: cores
        std::vector<CpuCore*> expired;
        bool anyExit = false;
        for (CpuCore& c : cores_) {
            if (c.mode == Mode::Switching && c.switchEnd == t) {
                startRunning(c, *c.current, t);
            } else if (c.mode == Mode::Running) {
                const bool burstDone =
                    pm_.inspect(*c.current, [](const ProcessControlBlock& p) { return !p.onCpuBurst(); });
                const ResourceAction* due = nextAction(*c.current);
                const bool stepDue = due && due->atCpu == cpuUsed(*c.current);
                if (runActions(c, t, burstDone)) continue;  // blocked on a resource
                if (burstDone) {
                    anyExit |= finishBurst(c, t);
                } else if (c.sliceEnd && *c.sliceEnd <= t) {
                    expired.push_back(&c);
                } else if (stepDue) {
                    // Woken only for a resource step: keep running, set the next wake-up.
                    scheduleCoreWakeup(c, t, pm_.inspect(*c.current, [](const ProcessControlBlock& p) {
                        return p.remainingInCurrentBurst();
                    }));
                }
            }
            if (stopped_) break;
        }
        if (stopped_) break;

        // B: I/O completions, then admissions (deferred ones first)
        for (Pid pid : ioDone) completeIo(pid, t);
        if (anyExit) retryPendingAdmissions(t);
        for (Pid pid : arrived) tryAdmit(pid, t);

        // C: expired quanta
        for (CpuCore* c : expired) {
            if (c->mode == Mode::Running) handleSliceExpiry(*c, t);
        }

        // D: policy timers
        if (timerFired) {
            for (const PriorityUpdate& u : policy_->onTimer(t)) {
                if (inheriting_.contains(u.pid)) continue;  // inheritance wins over aging
                pm_.modify(u.pid, [&u](ProcessControlBlock& p) { p.setEffectivePriority(u.newPriority); });
                log(t, LogEntry::Kind::PriorityChange, u.pid, std::nullopt, u.newPriority);
            }
        }

        // E: dispatch and preempt
        dispatchAndPreempt(t);
        if (stopped_) break;

        if (observer_) {
            InstantSnapshot snap;
            snap.time = t;
            for (const CpuCore& core : cores_) {
                snap.cores.push_back({core.id,
                                      core.mode == Mode::Idle ? "idle" : core.mode == Mode::Switching ? "switching" : "running",
                                      core.current});
            }
            snap.readyQueue = policy_->readyOrder();
            for (const auto& p : pm_.snapshotAll()) snap.states.emplace_back(p.pid(), p.state());
            observer_(snap);
        }

        if (const auto nt = policy_->nextTimer(t); nt && !timers_.contains(*nt)) {
            if (*nt <= t) throw InvalidOperation(policy_->name() + " requested a timer in the past");
            timers_.insert(*nt);
            events_.push(*nt, EventKind::PolicyTimer);
        }
    }

    if (!stopped_ && pm_.size() != pm_.pidsInState(ProcessState::Terminated).size()) {
        // Nothing left to happen but processes remain: only possible if they
        // wait for each other. Record it the same way as an online detection.
        const DetectionResult det = detectDeadlock(rm_.snapshot());
        if (!det.deadlocked) throw InvalidOperation("simulation ended with unfinished processes (engine bug)");
        DeadlockEvent ev;
        ev.time = now_;
        ev.processes = det.processes;
        ev.cycles = det.cycles;
        ev.state = renderResourceState(rm_.snapshot());
        ev.action = "stopped";
        deadlocks_.push_back(std::move(ev));
        stopped_ = true;
    }
    return buildResult();
}

SimulationResult SimulationEngine::buildResult() {
    SimulationResult r;
    r.algorithm = policy_->name();
    r.cores = config_.cores;
    r.contextSwitchCost = config_.contextSwitchCost;
    r.stoppedOnDeadlock = stopped_;
    r.deadlocks = deadlocks_;
    r.peakMemory = mem_.peakUsed();

    SimTime makespan = 0;
    for (const auto& p : pm_.snapshotAll()) {
        ProcessResult pr{};
        pr.pid = p.pid();
        pr.name = p.name();
        pr.category = p.category();
        pr.arrival = p.arrivalTime();
        pr.priority = p.basePriority();
        pr.totalCpu = p.totalCpuTime();
        pr.totalIo = p.totalIoTime();
        pr.killed = p.wasKilled();
        pr.finished = p.state() == ProcessState::Terminated && !p.wasKilled();
        pr.completion = p.completionTime().value_or(now_);
        pr.firstRun = p.firstRunTime().value_or(pr.completion);
        pr.turnaround = p.turnaroundTime().value_or(now_ - p.arrivalTime());
        pr.waiting = p.waitingTime().value_or(p.readyQueueTime());
        pr.response = p.responseTime().value_or(0);
        pr.readyTime = p.readyQueueTime();
        pr.maxReadyWait = maxReadyWait_[p.pid()];
        pr.switchOverhead = switchOverhead_[p.pid()];
        pr.dispatches = p.dispatchCount();
        pr.contextSwitches = p.contextSwitchCount();
        pr.preemptions = p.preemptionCount();
        pr.migrations = p.migrationCount();
        pr.starved = config_.starvationThreshold > 0 && pr.maxReadyWait > config_.starvationThreshold;
        makespan = std::max(makespan, pr.completion);
        r.processes.push_back(std::move(pr));
    }
    if (stopped_) makespan = now_;
    for (const CpuCore& c : cores_) {
        const SimTime idle = std::max<SimTime>(0, makespan - c.busyTicks - c.switchTicks);
        const double util = makespan > 0 ? 100.0 * static_cast<double>(c.busyTicks) /
                                               static_cast<double>(makespan)
                                         : 0.0;
        r.coreStats.push_back(CoreResult{c.id, c.busyTicks, c.switchTicks, idle, util});
    }
    // Close run slices still open when a deadlock stopped the run.
    for (std::size_t i = 0; i < cores_.size(); ++i) {
        if (cores_[i].mode == Mode::Running && now_ > runStart_[i]) {
            gantt_.push_back(GanttSlice{cores_[i].id, GanttSlice::Kind::Run, *cores_[i].current, runStart_[i], now_});
        }
    }
    std::stable_sort(gantt_.begin(), gantt_.end(), [](const GanttSlice& a, const GanttSlice& b) {
        return a.start != b.start ? a.start < b.start : a.core < b.core;
    });
    r.gantt = std::move(gantt_);
    r.log = std::move(log_);
    r.summary = summarize(r.processes, r.coreStats, makespan);
    return r;
}

SimulationResult simulate(const std::vector<ProcessSpec>& specs, std::unique_ptr<IScheduler> policy,
                          EngineConfig config) {
    SimulationEngine engine(std::move(config), std::move(policy));
    for (const auto& s : specs) engine.addProcess(s);
    return engine.run();
}

}  // namespace sched
