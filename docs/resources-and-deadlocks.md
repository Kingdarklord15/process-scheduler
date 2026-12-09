# Memory, resources, deadlocks and priority inversion

## Memory

`MemoryManager` is one capacity counter (`EngineConfig::memoryCapacity`,
0 = unlimited). A process's `memoryKb` is reserved at admission and returned
at exit or kill. A process that does not fit waits in NEW. Admission is FIFO,
so a small process never overtakes a large one that arrived earlier (test
`EngineMemory.AdmissionWaitsForMemory`). Placement and fragmentation are not
modelled.

## Resources

Resource types have a number of identical instances
(`EngineConfig::resourceTypes`). Each process has a *script*
(`ProcessSpec::resources`) of acquire and release steps at points of CPU
progress. A step at `atCpu = k` happens after the process has executed `k`
ticks. Acquires must come before its last tick. Anything still held at exit
is released automatically.

When an acquire cannot be satisfied, the process goes RUNNING → WAITING and
joins the resource manager's FIFO wait queue. When enough instances are
released, the request is granted (all-or-nothing) and the process goes
WAITING → READY. Requests later in the queue that already fit are granted
even if an earlier, larger request still cannot be. This avoids head-of-line
blocking at the risk of starving large requests.

A step that falls exactly on the end of a CPU burst: releases happen before
the process blocks for I/O; acquires wait for the start of the next burst.

Metric note: time blocked on a resource is part of the spec's waiting time
(`turnaround − CPU − I/O`), but not of READY time. So for processes that
wait on resources, `waiting = ready time + resource-blocked time`.

## Deadlock: the four conditions

| Condition | In this model |
|---|---|
| Mutual exclusion | an instance is held by one process at a time (always true) |
| Hold and wait | a process may hold instances while waiting for more (scripts allow it) |
| No preemption | instances are only released voluntarily, except under `DeadlockHandling::Preempt` |
| Circular wait | a cycle in the wait-for graph, reported with every detected deadlock |

Each `DeadlockEvent` records which conditions held, the deadlocked processes,
the cycles, a text dump of the allocation/request matrices and what was done.

## Detection

`detectDeadlock` implements the multi-instance matrix algorithm: starting
from `Available`, repeatedly finish any process whose request fits in
`Work`, then reclaim its allocation. Processes that can never finish are
deadlocked. Only processes that hold something are considered (a process
holding nothing cannot be part of a cycle). `waitForGraph` builds
`p → q` edges (p waits for a type q holds). `findCycles` runs Tarjan's
strongly-connected-components algorithm and reports one simple cycle per
component. `resourceGraphDot` exports the resource-allocation graph for
Graphviz.

The engine runs detection every time a process blocks on a resource, so a
deadlock is caught at the instant it forms.

## Handling strategies (`EngineConfig::deadlockHandling`)

| Strategy | What happens |
|---|---|
| `Detect` | stop the simulation and report (processes left unfinished) |
| `Terminate` | kill victims one at a time until detection is clean |
| `Preempt` | take every instance the victim holds; its pending request grows to (held + requested) and it goes to the back of the queue; repeat until clean |
| `Avoid` | Banker's algorithm: each process's maximum claim is derived from its script (peak simultaneous holdings). A request is granted only if the resulting state is safe, so a deadlock can never form |

Victim selection: least important (base priority, direction-aware), then
least CPU done (cheapest to lose), then highest PID. For preemption, the
process preempted least often so far comes first, so one process is not
victimised forever.

Preemption is an approximation: the victim keeps its CPU progress and
simply re-acquires its resources (as if its critical sections were
restartable). A real system would roll it back to a checkpoint.

`examples/deadlock_demo` runs one crossed-locks workload under all four
strategies. The textbook Banker's and detection examples (Silberschatz)
are unit tests.

## Starvation and aging

- Every process's longest single stay in READY is measured.
  `starvationThreshold` flags processes beyond it (`starved` in the results).
- Aging exists in `PriorityScheduler` (interval/step/limit) and in
  `MlfqScheduler` (aging threshold plus periodic boost).
- To see which configurations are starvation-prone, the benchmark suite
  reports starved counts and maximum waits per algorithm on identical
  workloads.

## Priority inversion and priority inheritance

Inversion: a low-priority process L holds a resource that a high-priority H
needs; a medium-priority M, which needs nothing, preempts L and so delays H
indefinitely.

With `EngineConfig::priorityInheritance`, after every resource event the
engine recomputes, to a fixpoint, each holder's priority as the best of its
own base priority and the (inherited) priorities of the processes waiting
for a resource type it holds. Chains (A waits on B, which waits on C) are
covered. A ready holder is re-ranked in its policy's queue. The inherited
priority is kept while the process holds the resource (it is not reset when
the process leaves the CPU) and is restored when it releases (`INHERIT` /
`RESTORE` log events).

Hand-computed demo (tests `PriorityInversion.*`): L(5) locks R at its cpu 1,
H(1) arrives at 2 and blocks on R, and M(3) arrives at 3.
- without inheritance, M runs 3–9 and H finishes at **t=14**;
- with inheritance, L runs at priority 1 from t=3, releases R at 6, and H
  finishes at **t=8**.
