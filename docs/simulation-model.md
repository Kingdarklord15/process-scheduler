# Simulation model

## Time and determinism

Time is integer ticks (`SimTime`). The engine (`SimulationEngine`) is
single-threaded and event-driven: it jumps from one event time to the next.
Events are ordered by `(time, insertion sequence)`, arrivals are inserted in
`(arrival time, PID)` order, and cores are always scanned in id order, so
the same workload and configuration always produce the same schedule. A
test re-runs random workloads and compares the Gantt data.

## Events

| Event | Produced when |
|---|---|
| `Arrival` | at a process's arrival time |
| `IoCompletion` | a process blocks, for `now + I/O burst` |
| `CoreWakeup` | a run starts, for `min(burst end, slice end)`; a switch starts, for its end |
| `PolicyTimer` | the policy asks for it (aging, boosts) |

A burst completion, quantum expiry and switch completion are all a
`CoreWakeup`: at that instant the engine inspects the core's state. A stale
wake-up (the process was preempted earlier) therefore needs no cancellation;
it finds nothing to do.

## Processing one instant `t`

0. Account CPU time of running processes up to `t` (`runFor`).
1. **Cores**, in id order: finish context switches (process starts running);
   finish CPU bursts (process blocks for I/O or exits); note expired quanta.
2. **I/O completions**, then **admissions**. Arrivals deferred by the
   multiprogramming limit are retried first, in FIFO order, when a process
   exits.
3. **Expired quanta**: if anything is ready, the process goes to the back of
   the ready queue (after step 2's processes); otherwise its slice is renewed.
4. **Policy timers** (aging, boosts).
5. **Dispatch** onto idle cores (lowest id first). Then, for preemptive
   policies, while the best waiting process should preempt some running
   process, preempt the *least deserving* running one (ties: lowest core
   id) and dispatch again.

## I/O

A process alternates `CPU (IO CPU)*`. When a CPU burst ends with I/O left,
the process goes RUNNING → WAITING and an `IoCompletion` is scheduled. Each
process has its own I/O device: I/O bursts overlap freely and never queue.
(Phase 8 adds shared resources with wait queues.) At completion it goes
WAITING → READY and re-enters the policy with reason `IoCompletion`.

## Context switches

The `Dispatcher` decides whether loading a process is a context switch.
It is a switch if a different process's context was last on the core. A
never-used core counts only if `chargeInitialDispatch` is set. The switch
is counted even when `contextSwitchCost` is 0. With a positive cost:

- the core is in `Switching` mode for `cost` ticks. That time is neither
  busy nor idle; it is reported as switch overhead;
- the process stays **READY** until the switch completes, so the time spent
  loading it counts as waiting, and response time is measured when it
  actually starts executing;
- a switch cannot be interrupted. A better process arriving meanwhile
  preempts the newly loaded process right after its switch completes (test
  `ContextSwitch.ArrivalDuringSwitchPreemptsAfterItCompletes`);
- simulated registers are saved into the PCB when a process leaves a core.
  When it is loaded again they are checked against its progress, which
  catches any bookkeeping error that would resume it at the wrong point.

This models OS dispatcher behaviour. No real hardware context switch happens.

## Metric identities (checked by property tests)

- `turnaround = CPU + I/O + waiting` for every process
- `waiting == time measured in READY` when no resources are used (switch-in
  time is READY time and I/O never queues); with resources, the time
  blocked on a resource is added (see `resources-and-deadlocks.md`)
- per core: `busy + switching + idle = makespan`
- total busy time over all cores = total CPU demand (work conservation)
- no two Gantt slices overlap on a core, and no process is in two places at once

## Multi-core

`EngineConfig::cores` sets the number of cores.

**Shared (global) ready queue.** This is the default for every policy. Idle
cores take the policy's best process (lowest core id first). For preemptive
policies, a better waiting process displaces the *least deserving* running
one. Migrations are frequent because a process resumes on whichever core is
free.

**Per-core queues** (`PerCoreScheduler`) wrap any policy, with one instance
per core:
- *placement*: arrivals go to the least-loaded allowed core (queued +
  running); a process that becomes ready again goes back to its last core
  (cache affinity);
- *preemption* is decided per core: a core's running process competes only
  with its own queue;
- *work stealing*: an idle core with an empty queue takes the back-most
  process of the longest queue that it is allowed to run;
- *load balancing*: every `balanceInterval` ticks, processes move from the
  longest queue to the shortest until lengths differ by at most one;
- *CPU affinity*: `ProcessSpec::affinityMask` (bit i = core i) is honoured
  by placement, stealing and balancing. The engine double-checks every
  dispatch and rejects restricted masks with global-queue policies.

The engine guarantees that a process is never on two cores at once. Every
random property test checks this, together with affinity, on all policy,
stealing and balancing combinations. With one core, `PerCoreScheduler`
produces exactly the same schedule as the global queue (test).

`examples/multicore_demo` compares 1 core, a shared queue, per-core queues,
stealing and balancing on one workload. Per-core queues avoid migrations but
leave cores unevenly loaded; stealing recovers the utilization with only a
few migrations.

## Concurrent execution mode

`ConcurrentExecutor` runs one real `std::thread` per simulated core, in
lock-step ticks with round-robin scheduling:

| Mechanism | Used for |
|---|---|
| `ProcessManager` (`std::shared_mutex`) | thread-safe process table, state transitions from all workers |
| `ConcurrentQueue` (mutex + condition variable) | shared ready queue; a process is popped by exactly one worker |
| `CyclicBarrier` (mutex + condition variable + generation counter) | ends each tick; its completion step runs alone and advances the clock |
| mutex-protected outbox | workers record re-queue / block / exit; applied at the end of the tick, so no process is re-dispatched within the same tick |
| `std::atomic` | clock, stop flag, completion and dispatch counters |

Which worker gets which process depends on the host OS's thread scheduler,
so with more than one worker the schedule is **not** repeatable. Tests check
invariants instead (work conservation, no process on two cores, metric
identities) and run under ThreadSanitizer. With a single worker the result
equals the deterministic engine's Round Robin exactly (test).

The host OS schedules *our threads*; the simulator schedules *simulated
processes*. The two are unrelated, which is why every algorithm comparison
uses the deterministic engine.
