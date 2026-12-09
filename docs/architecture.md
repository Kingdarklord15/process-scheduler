# Architecture

This document is the design of record for the simulator. Sections marked
**Implemented** exist in code and are covered by tests; everything else is the
agreed design for a later phase and is labelled with that phase. Nothing in
this document describes placeholder code as finished.

## 1. Goals and non-goals

**Goals**

- A deterministic, discrete-event model of OS CPU scheduling that gives
  bit-for-bit repeatable results for a given workload + seed + configuration.
- Pluggable scheduling policies behind one interface, so every algorithm runs
  on the *identical* engine and workload and comparisons are fair.
- A separate, genuinely concurrent execution mode (worker threads as cores)
  that exercises real synchronization, kept apart from the deterministic mode.
- Testability first: every policy has hand-computed expected schedules.

**Non-goals**

- This is not a kernel and performs no hardware context switching. "Registers"
  and "context switches" are simulated dispatcher behaviour.
- Simulated scheduling is unrelated to how the *host* OS schedules our
  threads. In concurrent mode the host scheduler decides when our worker
  threads run; we only control what they do with shared state (see §9).

## 2. Layering

```
            ┌───────────────────────────────────────────────┐
  UI        │ cli/  (argument parsing, text rendering)      │  Phase 11
            └───────────────┬───────────────────────────────┘
            ┌───────────────▼───────────────────────────────┐
  Facade    │ SimulationSession: config + workload → report │  Phase 3/11
            └───────────────┬───────────────────────────────┘
            ┌───────────────▼───────────────────────────────┐
  Engine    │ events/  SimulationEngine, EventQueue, Clock  │  Phase 3
            │ cpu/     CoreManager, Dispatcher, CpuCore     │  Phase 5/7
            │ scheduler/ IScheduler + policies              │  Phase 2/6
            └───────┬──────────────┬───────────────┬────────┘
            ┌───────▼─────┐ ┌──────▼──────┐ ┌──────▼────────┐
  Domain    │ process/    │ │ memory/     │ │ resources/    │
            │ PCB,        │ │ Memory-     │ │ ResourceMgr,  │
            │ ProcessMgr  │ │ Manager     │ │ Banker, RAG   │
            └─────────────┘ └─────────────┘ └───────────────┘
            ┌───────────────────────────────────────────────┐
  Output    │ metrics/ MetricsEngine, Report, CsvExporter   │  Phase 10
            └───────────────────────────────────────────────┘
  Shared    common/ types, errors                              Implemented
```

Dependency rule: arrows point down only. `process/` depends on nothing but
`common/`. Policies never touch the event queue; the engine never knows which
policy it is running. The CLI depends on the facade, never the reverse, so a
React dashboard can later sit on the same facade (via JSON export).

## 3. Core conventions (Implemented)

| Concept | Representation | Why |
|---|---|---|
| Simulation time | `SimTime = std::int64_t` integer ticks | No floating-point drift; exact, repeatable comparisons. |
| Process id | `Pid = std::int32_t`, assigned from 1, never reused within a run | Stable identity in logs, Gantt data and tests. |
| Core id | `CoreId = std::int32_t`, `std::optional<CoreId>` for "not on a core" | No sentinel confusion. |
| Priority | `Priority = std::int32_t`; direction is a policy setting (`lower-is-higher` by default) | Spec requires configurable direction. |
| Errors | Exception hierarchy rooted at `sched::SchedulerError` | Invalid input and broken invariants fail loudly, never silently. |
| Iteration order | Ordered containers (`std::map`) wherever results are observable | Determinism. |

## 4. Process module (Implemented — Phase 1)

### 4.1 Process states

```
          admit            dispatch
  NEW ──────────► READY ◄──────────► RUNNING ───exit──► TERMINATED
   │                ▲      preempt     │                   ▲
   │                │                  │ block (I/O,       │
   │                └──── wake ─── WAITING ◄─ resource)    │
   └────────────── kill (forced) ──────┴───────────────────┘
                     (also from READY and WAITING)
```

Legal transitions (everything else throws `InvalidStateTransition`):

| From → To | Meaning |
|---|---|
| NEW → READY | admission (long-term scheduler) |
| READY → RUNNING | dispatch |
| RUNNING → READY | preemption / quantum expiry / yield |
| RUNNING → WAITING | blocks on I/O or a resource |
| WAITING → READY | I/O done / resource granted |
| RUNNING → TERMINATED | normal exit after the last CPU burst |
| NEW/READY/WAITING → TERMINATED | forced kill (parent cascade, deadlock-recovery victim) |

Forced kills exist because Phase 8 deadlock recovery must terminate a victim
that is blocked, which the textbook five-state diagram has no edge for.
`RUNNING → RUNNING`, `WAITING → RUNNING` (must go through READY) and anything
out of `TERMINATED` are rejected.

### 4.2 Burst model

A process's work is a `BurstSequence`: strictly alternating CPU and I/O bursts
that begins and ends with CPU (`CPU (IO CPU)*`). Every burst must be > 0
ticks. A zero-length burst is rejected at creation with `InvalidProcessSpec`
rather than silently producing a zero-width Gantt slice or an instant-exit
process — a deliberate choice, tested as the "zero CPU burst" edge case.

The PCB holds a cursor: current burst index + remaining ticks in that burst.
`runFor(ticks)` consumes CPU only when RUNNING and on a CPU burst;
`completeIoBurst()` only when WAITING on an I/O burst. Running past a burst
boundary throws: the engine must schedule events exactly at burst ends.

### 4.3 ProcessControlBlock

Value type (copyable, no owning pointers). Fields map to the spec:

| Spec field | PCB member |
|---|---|
| PID, name, arrival, priority, parent | immutable identity (`pid()`, `name()`, `arrivalTime()`, `basePriority()`, `parentPid()`) |
| Effective priority | `effectivePriority()` — changed by aging (Phase 9), MLFQ (Phase 6), priority inheritance (Phase 9); `basePriority` never changes |
| State | `state()` + `transitionTo(state, now)` |
| Total / remaining CPU burst | `totalCpuTime()`, `remainingCpuTime()`, `totalIoTime()` |
| CPU and I/O burst sequences | `bursts()`, `currentBurst()`, `remainingInCurrentBurst()` |
| Completion / first response | `completionTime()`, `firstRunTime()` (`std::optional`) |
| Waiting / turnaround / response | `readyQueueTime()` (accumulated time in READY), `turnaroundTime()`, `responseTime()` |
| Context switches / preemptions | `dispatchCount()`, `contextSwitchCount()`, `preemptionCount()` |
| Core assignment | `assignedCore()`, `lastCore()` (for affinity and migration counting) |
| Memory | `memoryRequirement()` |
| Resource allocation info | `heldResources()`, `recordAllocation()`, `recordRelease()` |
| Simulated registers | `savedContext()` / `saveContext()` — written by the Dispatcher from Phase 5 |
| Children | `children()` |

Every transition carries the simulation time, and time may not run backwards
for one process (`TimeOrderViolation`). The PCB accrues READY time itself, so
"time spent in the ready queue" is measured, not inferred.

The PCB is **not** internally synchronized. In deterministic mode the single
engine thread owns all PCBs. In concurrent mode PCBs are only touched under the
ProcessManager's lock or while a core holds exclusive ownership of the process
(see §9).

### 4.4 ProcessManager

Owns the process table (`std::map<Pid, ProcessControlBlock>`; ordered for
deterministic listing). Responsibilities: validate specs, assign PIDs (atomic
counter), maintain parent/child links, admission control (a configurable
degree-of-multiprogramming limit; Phase 8 adds a memory check through the
same admission path), state transitions, and termination with a policy
for live children: `Cascade` (kill the subtree, deepest first) or `Orphan`
(children are detached, like reparenting to init).

Thread safety: a `std::shared_mutex` — many concurrent readers (snapshots,
queries), one writer. Callers never receive references that outlive the lock:
reads return copies (`snapshot`), and mutation goes through `transition(...)`
or `modify(pid, fn)`, which runs `fn` under the exclusive lock.

## 5. Scheduling policies (Phase 2, 6)

All policies implement one interface. The engine tells the policy *what
happened*; the policy answers *who runs next* and *whether to preempt*. Policies
hold only their own queues — they never mutate PCB state directly.

```cpp
class IScheduler {
public:
    virtual ~IScheduler() = default;
    virtual std::string_view name() const = 0;

    // A process became READY (arrival, I/O completion, preemption, wake-up).
    virtual void enqueue(const ProcessView& p, ReadyReason why, SimTime now) = 0;

    // Choose the next process for `core`, removing it from the ready set.
    virtual std::optional<Pid> pickNext(CoreId core, SimTime now) = 0;

    // Called when `candidate` becomes ready while `running` is on a core.
    virtual bool shouldPreempt(const ProcessView& running,
                               const ProcessView& candidate) const = 0;

    // Time slice for the process about to run (nullopt = run to burst end).
    virtual std::optional<SimTime> timeSlice(const ProcessView& p) const = 0;

    // Feedback hooks (MLFQ demotion, aging bookkeeping).
    virtual void onSliceExpired(Pid, SimTime now) {}
    virtual void onBlocked(Pid, SimTime now) {}
    virtual void onExit(Pid, SimTime now) {}
    virtual void onTick(SimTime now) {}      // aging / priority boost

    virtual bool empty() const = 0;
};
```

`ProcessView` is a read-only projection of the PCB (pid, arrival, priority,
remaining burst, etc.) so policies cannot corrupt process state.

| Policy | Ready structure | Preemptive | Tie-break |
|---|---|---|---|
| FCFS | FIFO deque | no | arrival time, then PID |
| SJF | min-heap on current CPU burst | no | arrival, then PID |
| SRTF | min-heap on remaining burst | yes, strictly shorter | arrival, then PID |
| Round Robin | circular FIFO | quantum | arrival-before-requeue (§6.2) |
| Priority | heap on effective priority | configurable | arrival, then PID |
| Multilevel Queue | fixed queues, each with its own `IScheduler` | between queues | queue priority |
| MLFQ | N levels, quantum per level, demote on full slice, periodic boost + aging | yes | level, then FIFO |

Multilevel queues are composites: each level owns a child `IScheduler`, so
"different algorithm per queue" is composition, not special-casing.

## 6. Discrete-event engine (Phase 3)

### 6.1 Events

`Event { SimTime time; EventKind kind; std::uint64_t seq; Pid pid; std::optional<CoreId> core; }`
kept in a `std::priority_queue` (min by key). Kinds: Arrival, IoCompletion,
CpuBurstCompletion, QuantumExpiry, ContextSwitchDone, PriorityUpdate.

Stale events (e.g. a quantum expiry for a process that already blocked) are
invalidated by a per-core *generation* counter carried in the event, rather
than by searching the heap.

> Implemented with one simplification: instead of per-core generation
> counters, a single `CoreWakeup` event re-inspects the core's state, so
> stale wake-ups are harmless. See `docs/simulation-model.md` for the exact
> per-instant phases as built.

### 6.2 Same-time ordering

Events at equal time are ordered by `(time, kind rank, seq)`, then **one
dispatch decision** is made after all events at that instant are applied:

1. CpuBurstCompletion — frees cores first
2. QuantumExpiry — running process is preempted, but re-queued *after* step 3/4
3. IoCompletion
4. Arrival
5. ContextSwitchDone
6. PriorityUpdate (aging / boost)
7. → dispatch on every idle core, lowest core id first

The consequence for Round Robin — a newly arrived process enters the ready
queue ahead of a process whose quantum expired at the same instant — matches
the convention in Silberschatz-style worked examples and is fixed by tests.
`seq` (insertion order) is the final tie-breaker, so the order is total and
deterministic.

## 7. CPU, dispatcher and context switching (Phase 5, 7)

- `CpuCore`: state (Idle / Switching / Busy), current pid, busy/idle/switch
  tick counters, generation counter.
- `Dispatcher`: performs a switch on a core as a timed activity: save the
  outgoing `CpuContext` into its PCB, spend `contextSwitchCost` ticks in
  Switching, restore the incoming context, then RUNNING. Switching ticks are
  counted separately from idle and busy ticks. Switching from idle into a
  process counts as a dispatch; whether that is also counted as a "context
  switch" is a documented configuration choice (default: yes, it is a
  dispatch-latency cost).
- `CoreManager`: owns the cores, ready-queue topology (one global queue or
  per-core queues), affinity masks, migration counting, periodic load
  balancing and work stealing. Invariant checked after every step: a pid is
  assigned to at most one core.

## 8. Memory, resources and deadlock (Phase 8, 9)

- `MemoryManager`: contiguous capacity accounting; admission fails or
  defers when memory is insufficient.
- `ResourceManager`: resource types with instance counts, allocation and
  request matrices, per-resource FIFO wait queues. Requests that cannot be
  satisfied move the process RUNNING → WAITING.
- `ResourceAllocationGraph` / `WaitForGraph`: cycle detection by DFS
  (single-instance) and the matrix detection algorithm (multi-instance).
- `BankersAlgorithm`: safe-state check returning the safe sequence or the
  reason it is unsafe; used as an optional admission filter on requests.
- Recovery: victim selection (lowest priority, then least work done) with
  forced termination or resource preemption + rollback.
- Priority inversion: a scenario builder plus priority inheritance in the
  resource manager (holder's effective priority raised to the highest waiter,
  restored on release).

## 9. Execution modes

| | Deterministic mode | Concurrent mode |
|---|---|---|
| Threads | one | one worker thread per simulated core + coordinator |
| Time | event-driven virtual clock | virtual ticks advanced by a barrier each tick |
| Use | all algorithm comparisons, tests with exact expectations | demonstrating synchronization; invariants tested, not exact schedules |
| Sync | none needed | `std::shared_mutex` on process table, mutex + condition variable ready queue, `std::atomic` counters, `std::counting_semaphore` for core slots, `std::barrier` per tick |

Both modes reuse the same policies and PCBs; only the driver differs.

## 10. Metrics definitions (Phase 10)

- Turnaround = completion − arrival
- Waiting (spec definition) = turnaround − total CPU − total I/O. A process
  stays READY while it is being switched in, so this equals the measured
  `readyQueueTime()` exactly (asserted by property tests); the switch part is
  reported separately per process as `switchOverhead`.
- Response = first time on CPU − arrival. "On CPU" means after the
  dispatching context switch completes.
- CPU utilization = busy ticks / (cores × makespan) × 100. Switching ticks
  are *not* busy; they are reported as scheduling overhead.
- Throughput = completed processes / makespan.
- Fairness = Jain's index over per-process slowdown (turnaround ÷ service).

## 11. Testing strategy

- GoogleTest, one test binary per module group, registered with CTest.
- Policies: hand-computed schedules (Gantt slices, per-process metrics) for
  small workloads, including ties and simultaneous arrivals.
- Property checks on random seeded workloads: work conservation, no process
  on two cores, every process terminates, metric identities hold.
- Build presets for ASan+UBSan and TSan; Valgrind run on the test binaries.

## 12. Phase plan

| Phase | Content | Status |
|---|---|---|
| 1 | Architecture, PCB, process states, ProcessManager | **Done** |
| 2 | IScheduler, FCFS, SJF, SRTF, RR, Priority (+aging, starvation flag) | **Done** |
| 3 | Discrete-event engine, event ordering | **Done** |
| 4 | I/O bursts and WAITING | **Done** |
| 5 | Dispatcher, context-switch cost, simulated registers | **Done** |
| 6 | Multilevel Queue, MLFQ, aging, boost | **Done** |
| 7 | Multi-core, affinity, migration, load balancing, work stealing, concurrent mode | **Done** |
| 8 | Memory, resources, RAG, Banker's, detection and recovery | **Done** |
| 9 | Starvation detection, priority inversion, inheritance | **Done** |
| 10 | Metrics engine, workload generator, benchmarks | **Done** |
| 11 | CLI, text Gantt, CSV/JSON export, Python plots | **Done** |
| 12 | Hardening, documentation | **Done** |
