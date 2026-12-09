#pragma once

#include <cstddef>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "cpu/cpu_core.hpp"
#include "cpu/dispatcher.hpp"
#include "events/event.hpp"
#include "memory/memory_manager.hpp"
#include "metrics/simulation_result.hpp"
#include "process/process_manager.hpp"
#include "resources/resource_manager.hpp"
#include "scheduler/priority.hpp"
#include "scheduler/scheduler.hpp"

namespace sched {

/// What the engine does when processes compete for resources.
enum class DeadlockHandling : std::uint8_t {
    Detect,     ///< detect on every resource wait; stop the run and report
    Terminate,  ///< detect; kill victims until the deadlock is gone
    Preempt,    ///< detect; take a victim's resources (it must re-acquire them all)
    Avoid,      ///< Banker's algorithm: never enter an unsafe state
};

struct EngineConfig {
    int cores = 1;
    SimTime contextSwitchCost = 0;       ///< ticks per context switch
    bool chargeInitialDispatch = true;   ///< first load onto a fresh core costs a switch
    std::size_t maxActiveProcesses = std::numeric_limits<std::size_t>::max();
    SimTime starvationThreshold = 0;     ///< flag processes waiting longer (0 = off)
    SimTime timeLimit = SimTime{1} << 50;  ///< safety stop for runaway simulations
    bool recordLog = true;               ///< keep the event history (off for big benchmarks)

    // Phase 8: memory and resources
    MemoryKb memoryCapacity = 0;         ///< 0 = unlimited; otherwise gates admission
    std::vector<std::pair<std::string, std::int32_t>> resourceTypes{};  ///< name, instances
    DeadlockHandling deadlockHandling = DeadlockHandling::Detect;

    // Phase 9: priority inversion mitigation
    bool priorityInheritance = false;
    PriorityDirection priorityDirection = PriorityDirection::LowerIsHigher;
};

/// State of the machine at the end of one simulated instant (for tracing).
struct InstantSnapshot {
    struct Core {
        CoreId id;
        const char* mode;          ///< "idle", "switching", "running"
        std::optional<Pid> pid;
    };
    SimTime time = 0;
    std::vector<Core> cores;
    std::vector<Pid> readyQueue;   ///< in the order the policy would run them
    std::vector<std::pair<Pid, ProcessState>> states;
};

/// Deterministic, single-threaded discrete-event simulator.
///
/// At each instant `t` the engine:
///   0. accounts CPU time of running processes up to `t`;
///   A. handles cores: context switches that complete, resource steps that
///      are due, CPU bursts that complete (block for I/O or exit), quanta
///      that expire (noted);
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

    /// Run to completion (or until a deadlock stops it). May be called once.
    SimulationResult run();

    [[nodiscard]] const ProcessManager& processes() const noexcept { return pm_; }
    [[nodiscard]] const IScheduler& policy() const noexcept { return *policy_; }
    [[nodiscard]] const ResourceManager& resources() const noexcept { return rm_; }

    /// Called at the end of every simulated instant (tracing / step views).
    void setObserver(std::function<void(const InstantSnapshot&)> observer) { observer_ = std::move(observer); }

private:
    void syncRunning(SimTime t);
    void startRunning(CpuCore& core, Pid pid, SimTime t);
    void dispatch(CpuCore& core, Pid pid, SimTime t);
    void leaveCore(CpuCore& core, SimTime t);
    bool finishBurst(CpuCore& core, SimTime t);  // returns true on exit
    void preemptCore(CpuCore& core, SimTime t, ReadyReason reason);
    void handleSliceExpiry(CpuCore& core, SimTime t);
    void completeIo(Pid pid, SimTime t);
    bool admitNow(Pid pid, SimTime t);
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

    // resources (Phase 8/9)
    [[nodiscard]] const ResourceAction* nextAction(Pid pid) const;
    [[nodiscard]] SimTime cpuUsed(Pid pid) const;
    bool runActions(CpuCore& core, SimTime t, bool atBurstEnd);  // true if the process blocked
    void syncHeld(Pid pid);
    void wakeGranted(const std::vector<Pid>& pids, SimTime t);
    void releaseEverything(Pid pid, SimTime t);
    void handleDeadlocks(SimTime t);
    void killVictim(Pid pid, SimTime t);
    [[nodiscard]] Pid chooseVictim(const std::vector<Pid>& candidates, bool preferFewestPreemptions) const;
    [[nodiscard]] bool better(Priority a, Priority b) const noexcept;
    void recomputeInheritance(SimTime t);
    void changeEffectivePriority(Pid pid, Priority p, SimTime t, LogEntry::Kind kind);

    EngineConfig config_;
    std::unique_ptr<IScheduler> policy_;
    ProcessManager pm_;
    Dispatcher dispatcher_;
    MemoryManager mem_;
    ResourceManager rm_;
    std::vector<CpuCore> cores_;
    std::vector<SimTime> runStart_;  // per core: start of the open Run slice
    EventQueue events_;
    std::set<SimTime> timers_;
    std::deque<Pid> pendingAdmission_;

    std::unordered_map<Pid, SimTime> readySince_;
    std::unordered_map<Pid, SimTime> maxReadyWait_;
    std::unordered_map<Pid, SimTime> switchOverhead_;

    std::unordered_map<Pid, std::size_t> actionIdx_;   // next resource step per process
    std::set<Pid> resourceBlocked_;
    std::set<Pid> inheriting_;                         // processes running with an inherited priority
    std::unordered_map<Pid, std::uint32_t> preemptedAsVictim_;
    std::vector<DeadlockEvent> deadlocks_;
    bool stopped_ = false;
    SimTime now_ = 0;

    std::vector<GanttSlice> gantt_;
    std::vector<LogEntry> log_;
    bool ran_ = false;
    std::function<void(const InstantSnapshot&)> observer_;
};

/// Convenience: run `specs` under `policy` with `config`.
SimulationResult simulate(const std::vector<ProcessSpec>& specs,
                          std::unique_ptr<IScheduler> policy, EngineConfig config = {});

}  // namespace sched
