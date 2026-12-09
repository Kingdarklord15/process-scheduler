#pragma once

#include <cstddef>
#include <deque>
#include <limits>
#include <memory>
#include <set>
#include <unordered_map>
#include <vector>

#include "cpu/cpu_core.hpp"
#include "cpu/dispatcher.hpp"
#include "events/event.hpp"
#include "metrics/simulation_result.hpp"
#include "process/process_manager.hpp"
#include "scheduler/scheduler.hpp"

namespace sched {

struct EngineConfig {
    int cores = 1;
    SimTime contextSwitchCost = 0;       ///< ticks per context switch
    bool chargeInitialDispatch = true;   ///< first load onto a fresh core costs a switch
    std::size_t maxActiveProcesses = std::numeric_limits<std::size_t>::max();
    SimTime starvationThreshold = 0;     ///< flag processes waiting longer (0 = off)
    SimTime timeLimit = SimTime{1} << 50;  ///< safety stop for runaway simulations
    bool recordLog = true;               ///< keep the event history (off for big benchmarks)
};

/// Deterministic, single-threaded discrete-event simulator.
///
/// At each instant `t` the engine:
///   0. accounts CPU time of running processes up to `t`;
///   A. handles cores: context switches that complete, CPU bursts that
///      complete (block for I/O or exit), quanta that expire (noted);
///   B. applies I/O completions, then admissions of new arrivals;
///   C. resolves expired quanta: requeue behind B's processes, or renew the
///      slice when nothing else is ready;
///   D. applies policy timers (aging / boosts);
///   E. dispatches onto idle cores (lowest core id first) and, for
///      preemptive policies, preempts the least deserving running process
///      while a strictly better one is waiting.
/// Events at equal times are otherwise ordered by insertion, and arrivals
/// are inserted in (arrival time, PID) order, so every run is repeatable.
///
/// A context switch is not interruptible. A process being switched in stays
/// READY until the switch completes (so READY time == waiting time).
class SimulationEngine {
public:
    SimulationEngine(EngineConfig config, std::unique_ptr<IScheduler> policy);

    /// Add a process before `run()`. Returns its PID.
    Pid addProcess(ProcessSpec spec);

    /// Run to completion. May be called once.
    SimulationResult run();

    [[nodiscard]] const ProcessManager& processes() const noexcept { return pm_; }
    [[nodiscard]] const IScheduler& policy() const noexcept { return *policy_; }

private:
    void syncRunning(SimTime t);
    void startRunning(CpuCore& core, Pid pid, SimTime t);
    void dispatch(CpuCore& core, Pid pid, SimTime t);
    void leaveCore(CpuCore& core, SimTime t);
    bool finishBurst(CpuCore& core, SimTime t);  // returns true on exit
    void preemptCore(CpuCore& core, SimTime t, ReadyReason reason);
    void handleSliceExpiry(CpuCore& core, SimTime t);
    void completeIo(Pid pid, SimTime t);
    void tryAdmit(Pid pid, SimTime t);
    void retryPendingAdmissions(SimTime t);
    void makeReady(Pid pid, ReadyReason reason, SimTime t);
    void dispatchIdleCores(SimTime t);
    void dispatchAndPreempt(SimTime t);
    void scheduleCoreWakeup(const CpuCore& core, SimTime t, SimTime burstRemaining);
    void log(SimTime t, LogEntry::Kind kind, Pid pid, std::optional<CoreId> core = std::nullopt,
             std::int64_t value = 0);
    [[nodiscard]] ProcessView view(Pid pid) const;
    SimulationResult buildResult();

    EngineConfig config_;
    std::unique_ptr<IScheduler> policy_;
    ProcessManager pm_;
    Dispatcher dispatcher_;
    std::vector<CpuCore> cores_;
    std::vector<SimTime> runStart_;  // per core: start of the open Run slice
    EventQueue events_;
    std::set<SimTime> timers_;
    std::deque<Pid> pendingAdmission_;

    std::unordered_map<Pid, SimTime> readySince_;
    std::unordered_map<Pid, SimTime> maxReadyWait_;
    std::unordered_map<Pid, SimTime> switchOverhead_;

    std::vector<GanttSlice> gantt_;
    std::vector<LogEntry> log_;
    bool ran_ = false;
};

/// Convenience: run `specs` under `policy` with `config`.
SimulationResult simulate(const std::vector<ProcessSpec>& specs,
                          std::unique_ptr<IScheduler> policy, EngineConfig config = {});

}  // namespace sched
