#include "events/simulation_engine.hpp"

#include <algorithm>
#include <string>
#include <utility>

#include "common/errors.hpp"
#include "metrics/metrics.hpp"

namespace sched {

using Mode = CpuCore::Mode;

SimulationEngine::SimulationEngine(EngineConfig config, std::unique_ptr<IScheduler> policy)
    : config_(config),
      policy_(std::move(policy)),
      pm_(ProcessManager::Config{config.maxActiveProcesses}),
      dispatcher_(config.contextSwitchCost, config.chargeInitialDispatch) {
    if (!policy_) throw InvalidOperation("a scheduling policy is required");
    if (config_.cores < 1) throw InvalidOperation("at least one core is required");
    if (config_.contextSwitchCost < 0) throw InvalidOperation("context switch cost must be >= 0");
    if (config_.starvationThreshold < 0) throw InvalidOperation("starvation threshold must be >= 0");
    cores_.resize(static_cast<std::size_t>(config_.cores));
    for (std::size_t i = 0; i < cores_.size(); ++i) cores_[i].id = static_cast<CoreId>(i);
    runStart_.assign(cores_.size(), 0);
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
    scheduleCoreWakeup(core, t, v.burstRemaining);
    policy_->onDispatched(v, core.id, t);
    log(t, LogEntry::Kind::Dispatch, pid, core.id);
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
    pm_.modify(pid, [](ProcessControlBlock& p) {
        Dispatcher::save(p);
        // An aging boost lasts until the process has had the CPU. Dropping it
        // at dispatch instead would let a waiting process preempt it at once
        // (and vice versa): a livelock when switches cost time.
        p.resetEffectivePriority();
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

void SimulationEngine::tryAdmit(Pid pid, SimTime t) {
    if (!pendingAdmission_.empty() || !pm_.admit(pid, t)) {
        pendingAdmission_.push_back(pid);  // keep FIFO order among deferred arrivals
        log(t, LogEntry::Kind::AdmissionDeferred, pid);
        return;
    }
    makeReady(pid, ReadyReason::Arrival, t);
    log(t, LogEntry::Kind::Arrival, pid);
}

void SimulationEngine::retryPendingAdmissions(SimTime t) {
    while (!pendingAdmission_.empty() && pm_.admit(pendingAdmission_.front(), t)) {
        const Pid pid = pendingAdmission_.front();
        pendingAdmission_.pop_front();
        makeReady(pid, ReadyReason::Arrival, t);
        log(t, LogEntry::Kind::Arrival, pid);
    }
}

void SimulationEngine::dispatchIdleCores(SimTime t) {
    for (CpuCore& c : cores_) {
        if (c.mode != Mode::Idle || policy_->empty()) continue;
        if (const auto next = policy_->pickNext(c.id, t)) dispatch(c, *next, t);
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
                if (const auto next = policy_->pickNext(c.id, t)) dispatch(c, *next, t);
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
    }
    std::sort(arrivals.begin(), arrivals.end());
    for (const auto& [at, pid] : arrivals) events_.push(at, EventKind::Arrival, pid);

    while (!events_.empty()) {
        const SimTime t = events_.nextTime();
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
                if (burstDone) {
                    anyExit |= finishBurst(c, t);
                } else if (c.sliceEnd && *c.sliceEnd <= t) {
                    expired.push_back(&c);
                }
            }
        }

        // B: I/O completions, then admissions (deferred ones first)
        for (Pid pid : ioDone) completeIo(pid, t);
        if (anyExit) retryPendingAdmissions(t);
        for (Pid pid : arrived) tryAdmit(pid, t);

        // C: expired quanta
        for (CpuCore* c : expired) handleSliceExpiry(*c, t);

        // D: policy timers
        if (timerFired) {
            for (const PriorityUpdate& u : policy_->onTimer(t)) {
                pm_.modify(u.pid, [&u](ProcessControlBlock& p) { p.setEffectivePriority(u.newPriority); });
                log(t, LogEntry::Kind::PriorityChange, u.pid, std::nullopt, u.newPriority);
            }
        }

        // E: dispatch and preempt
        dispatchAndPreempt(t);

        if (const auto nt = policy_->nextTimer(t); nt && !timers_.contains(*nt)) {
            if (*nt <= t) throw InvalidOperation(policy_->name() + " requested a timer in the past");
            timers_.insert(*nt);
            events_.push(*nt, EventKind::PolicyTimer);
        }
    }

    if (pm_.size() != pm_.pidsInState(ProcessState::Terminated).size()) {
        throw InvalidOperation("simulation ended with unfinished processes (engine bug)");
    }
    return buildResult();
}

SimulationResult SimulationEngine::buildResult() {
    SimulationResult r;
    r.algorithm = policy_->name();
    r.cores = config_.cores;
    r.contextSwitchCost = config_.contextSwitchCost;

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
        pr.completion = *p.completionTime();
        pr.firstRun = p.firstRunTime().value_or(pr.completion);
        pr.turnaround = *p.turnaroundTime();
        pr.waiting = *p.waitingTime();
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
    for (const CpuCore& c : cores_) {
        const SimTime idle = std::max<SimTime>(0, makespan - c.busyTicks - c.switchTicks);
        const double util = makespan > 0 ? 100.0 * static_cast<double>(c.busyTicks) /
                                               static_cast<double>(makespan)
                                         : 0.0;
        r.coreStats.push_back(CoreResult{c.id, c.busyTicks, c.switchTicks, idle, util});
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
    SimulationEngine engine(config, std::move(policy));
    for (const auto& s : specs) engine.addProcess(s);
    return engine.run();
}

}  // namespace sched
