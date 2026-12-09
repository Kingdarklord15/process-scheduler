# Scheduling algorithms

Every policy implements `IScheduler` (`include/scheduler/scheduler.hpp`) and
runs on the same engine, so results are directly comparable. Ready sets use
`ReadySet<Key>`: a `std::set` ordered by `(key, insertion sequence)` plus a
PID index, giving O(log n) insert / pop / erase / re-key and FIFO order among
equal keys.

| Policy | Class | Key | Preemptive | Slice | Tie-break |
|---|---|---|---|---|---|
| FCFS | `FcfsScheduler` | none (FIFO) | no | none | entry order into the ready queue; simultaneous arrivals by PID |
| SJF | `ShortestJobScheduler(false)` | length of the next CPU burst | no | none | FCFS |
| SRTF | `ShortestJobScheduler(true)` | remaining time of the current CPU burst | strictly shorter candidate | none | FCFS |
| Round Robin | `RoundRobinScheduler(q)` | none (circular FIFO) | at quantum expiry | `q` | arrival before re-queued process at the same instant |
| Priority | `PriorityScheduler{...}` | effective priority (direction configurable) | optional, strictly higher | none | FCFS |
| Multilevel Queue | `MultilevelQueueScheduler` | fixed queue by category, then the queue's own policy | between queues (configurable) + child's rule | child's | child's |
| MLFQ | `MlfqScheduler{...}` | current level, FIFO within level | higher level preempts lower | remaining allotment at the level | FIFO |

## Notes per policy

**FCFS.** Non-preemptive. Processes returning from I/O join the back of the
queue at the moment their I/O finishes. Shows the convoy effect (test
`Fcfs.ConvoyEffect`).

**SJF / SRTF.** Ranked by the *current CPU burst*, not the total job, because
that is what the scheduler can know about a process with I/O. Burst lengths
are given by the workload (an oracle); the classic exponential-average
predictor is not modelled. SRTF preempts only on a strictly shorter burst,
so equal remaining times never cause a switch.

**Round Robin.** When a quantum expires and nothing else is ready, the slice
is renewed: no switch and no preemption is counted. A process that arrives
at the same instant a quantum expires is queued ahead of the expired process.

**Priority.** `PriorityDirection::LowerIsHigher` (default, 0 = most important)
or `HigherIsHigher`. Optional aging: every `agingInterval` ticks, each process
that has waited a full interval improves by `agingStep`, never beyond
`agingLimit`. The engine copies aged values into the PCB's effective priority
(logged as `PRIORITY` events). The boost is kept while the process runs and
dropped when it leaves the CPU. Dropping it at dispatch can livelock:
an aged waiter and the newly loaded process keep preempting each other while
every switch costs time. A random property test caught this bug.

## Starvation

The engine measures, for every process, the longest single stay in READY
(`maxReadyWait`). With `EngineConfig::starvationThreshold > 0`, processes
over the threshold are flagged `starved` and counted in the summary (test
`Priority.StarvationIsFlagged`).

**Multilevel Queue.** A composite: each queue owns a child `IScheduler`
(any policy, e.g. RR for system, RR with a larger quantum for interactive,
FCFS for batch). A process is routed by its `category` once and stays in
that queue. Queue 0 has the highest priority. With `preemptBetweenQueues`, a
process arriving in a higher queue preempts a running lower-queue process.
Within a queue, the child policy's own preemption rule applies. Timers (e.g.
a child's aging) are forwarded only to the child whose timer is due.

**MLFQ.** Follows the OSTEP rules:
1. A higher level runs first; within a level, round robin.
2. New processes start at level 0.
3. A process that uses up its *allotment* at a level (the level's quantum,
   counted across I/O bursts) drops one level. Blocking just before the
   quantum ends therefore cannot game the scheduler (test
   `Mlfq.AllotmentIsCountedAcrossIoBursts`).
4. Every `boostInterval` ticks every process returns to level 0, keeping
   its relative order.
5. Aging: a ready process waiting `agingThreshold` ticks below level 0 moves
   up one level. Aging deadlines are kept in an ordered set, so the next
   timer is found in O(log n).

A higher-level process preempts a lower-level one. The bottom level is FCFS
(`lastLevelFcfs`) or RR with the last quantum. A lone process whose slice
expires is demoted but keeps running: one continuous Gantt slice.
