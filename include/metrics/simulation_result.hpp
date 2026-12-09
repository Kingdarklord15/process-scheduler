#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "common/types.hpp"

namespace sched {

/// One contiguous stretch of a core doing one thing (idle time is the gaps).
struct GanttSlice {
    enum class Kind : std::uint8_t { Run, Switch };
    CoreId core;
    Kind kind;
    Pid pid;  ///< process running, or being switched in
    SimTime start;
    SimTime end;

    friend bool operator==(const GanttSlice&, const GanttSlice&) = default;
};

/// Entry of the execution timeline / event history.
struct LogEntry {
    enum class Kind : std::uint8_t {
        Arrival,           ///< process arrived and was admitted
        AdmissionDeferred, ///< multiprogramming limit reached; waits in NEW
        SwitchStart,       ///< context switch onto a core began
        Dispatch,          ///< process started running on a core
        Preempt,           ///< taken off the core by a better process
        SliceExpired,      ///< quantum used up, back to the ready queue
        SliceRenewed,      ///< quantum used up, but nothing else ready
        Block,             ///< CPU burst done, started I/O
        IoComplete,        ///< I/O done, back to ready
        Exit,              ///< last CPU burst done
        PriorityChange,    ///< aging changed the effective priority
        ResourceAcquire,   ///< got the instances immediately (value = resource id)
        ResourceWait,      ///< blocked waiting for a resource (value = resource id)
        ResourceGranted,   ///< a waited-for request was granted
        ResourceRelease,   ///< released instances (value = resource id)
        Deadlock,          ///< part of a detected deadlock
        Killed,            ///< terminated as a deadlock-recovery victim
        ResourcePreempted, ///< resources taken away to break a deadlock
        PriorityInherit,   ///< raised by priority inheritance (value = new priority)
        PriorityRestore,   ///< inheritance ended (value = restored priority)
    };
    SimTime time;
    Kind kind;
    Pid pid;
    std::optional<CoreId> core;
    std::int64_t value = 0;  ///< kind-specific (new priority, I/O length, ...)
};

[[nodiscard]] const char* toString(LogEntry::Kind k) noexcept;

struct ProcessResult {
    Pid pid;
    std::string name;
    std::string category;
    SimTime arrival;
    Priority priority;
    SimTime totalCpu;
    SimTime totalIo;
    SimTime completion;
    SimTime firstRun;
    SimTime turnaround;      ///< completion - arrival
    SimTime waiting;         ///< turnaround - CPU - I/O
    SimTime response;        ///< first run - arrival
    SimTime readyTime;       ///< measured time in READY (== waiting, see docs)
    SimTime maxReadyWait;    ///< longest single stay in READY
    SimTime switchOverhead;  ///< switch ticks spent loading this process
    std::uint32_t dispatches;
    std::uint32_t contextSwitches;
    std::uint32_t preemptions;
    std::uint32_t migrations;
    bool starved;            ///< maxReadyWait exceeded the configured threshold
    bool finished = true;    ///< ran to completion (false: killed or simulation stopped)
    bool killed = false;     ///< deadlock-recovery victim
};

/// One deadlock found during a run, and what was done about it.
struct DeadlockEvent {
    SimTime time;
    std::vector<Pid> processes;            ///< deadlocked processes
    std::vector<std::vector<Pid>> cycles;  ///< circular waits (wait-for graph)
    std::string action;                    ///< "stopped", "terminated victims", "preempted resources"
    std::vector<Pid> victims;
    std::string state;                     ///< allocation/request matrices at detection
    // The four Coffman conditions as observed in this deadlock:
    bool mutualExclusion = true;   ///< instances are never shared (model property)
    bool holdAndWait = true;       ///< every deadlocked process holds and waits
    bool noPreemption = true;      ///< false when recovery preempts resources
    bool circularWait = true;      ///< a cycle exists in the wait-for graph
};

struct CoreResult {
    CoreId core;
    SimTime busy;
    SimTime switching;
    SimTime idle;
    double utilization;  ///< busy / makespan * 100
};

struct Summary {
    std::size_t processes = 0;
    std::size_t completed = 0;       ///< averages are over completed processes only
    std::size_t killed = 0;
    SimTime makespan = 0;            ///< time 0 .. last completion
    double avgWaiting = 0;
    double avgTurnaround = 0;
    double avgResponse = 0;
    double cpuUtilization = 0;       ///< busy / (cores * makespan) * 100
    double switchOverheadPct = 0;    ///< switching / (cores * makespan) * 100
    double throughput = 0;           ///< processes per tick
    std::uint64_t contextSwitches = 0;
    std::uint64_t preemptions = 0;
    std::uint64_t migrations = 0;
    SimTime maxWaiting = 0;
    SimTime maxReadyWait = 0;
    std::size_t starved = 0;
    double fairness = 0;             ///< Jain's index over slowdown, 1 = perfectly fair
};

struct SimulationResult {
    std::string algorithm;
    int cores = 1;
    SimTime contextSwitchCost = 0;
    std::vector<ProcessResult> processes;  ///< ordered by PID
    std::vector<CoreResult> coreStats;
    std::vector<GanttSlice> gantt;          ///< ordered by (start, core)
    std::vector<LogEntry> log;              ///< chronological
    std::vector<DeadlockEvent> deadlocks;
    bool stoppedOnDeadlock = false;
    MemoryKb peakMemory = 0;
    Summary summary;
};

}  // namespace sched
