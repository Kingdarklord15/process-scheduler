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
- `waiting == time measured in READY` (because switch-in time is READY time
  and I/O never queues)
- per core: `busy + switching + idle = makespan`
- total busy time over all cores = total CPU demand (work conservation)
- no two Gantt slices overlap on a core, and no process is in two places at once

## Multi-core (basic)

`EngineConfig::cores` sets the number of cores. All cores share the policy's
global ready queue. Migration is counted whenever a process resumes on a
different core than last time. Per-core queues, affinity, load balancing and
work stealing come in Phase 7.
