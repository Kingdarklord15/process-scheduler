# Process Scheduler Simulator (C++20)

A deterministic, discrete-event simulator of operating-system process
management and CPU scheduling. It covers the five-state process model, nine
scheduling policies, I/O blocking, context-switch cost, multi-core scheduling
with work stealing, resource allocation with deadlock detection / recovery /
Banker's avoidance, priority inversion with priority inheritance, and a
benchmark suite. It also has a separate, genuinely multithreaded execution
mode.

> This is a **simulation** of OS dispatcher behaviour. It does not perform
> hardware context switches, and the scheduling it models is independent of how
> the host OS schedules the simulator's own threads.

![Colored Gantt chart in the terminal](docs/images/cli-gantt.png)

<table>
<tr>
<td width="50%"><img src="docs/images/cli-compare.png" alt="scheduler compare"><br><sub><code>scheduler compare</code>: every algorithm on the same workload, best value per column in green</sub></td>
<td width="50%"><img src="docs/images/html-report.png" alt="HTML report"><br><sub><code>scheduler export --format html</code>: interactive report for the browser (<a href="docs/example-report.html">example</a>)</sub></td>
</tr>
</table>

## Highlights

| Area | What is implemented |
|---|---|
| Processes | PCB with a strict 5-state machine (illegal transitions throw), CPU/I-O burst sequences, per-state time accounting, parent/child trees, thread-safe process table |
| Scheduling | FCFS, SJF, SRTF, Round Robin, Priority (preemptive or not, configurable direction, aging), Multilevel Queue (a policy per queue), MLFQ (allotments, demotion, aging, boost), all behind one `IScheduler` interface |
| Engine | Discrete-event simulation with a fixed, documented same-instant order; bit-for-bit repeatable |
| Context switches | Configurable cost, non-interruptible switches, switch time kept separate from idle time, simulated register save/restore with an integrity check |
| Multi-core | Shared or per-core ready queues, CPU affinity, migration counting, work stealing, periodic load balancing |
| Concurrency | Threaded mode with one `std::thread` per core, a mutex/condition-variable barrier, a concurrent queue and atomics; clean under ThreadSanitizer |
| Resources | Memory-gated admission, multi-instance resources, per-process lock scripts, wait queues |
| Deadlocks | Matrix detection, wait-for graph with cycle reporting, the four Coffman conditions per deadlock, recovery by termination or preemption, Banker's avoidance |
| Starvation / inversion | Starvation detection, aging, priority-inversion demo, priority inheritance (including chains) |
| Metrics | Waiting, turnaround, response, utilization, switch overhead, throughput, preemptions, migrations, max wait, Jain fairness |
| Tooling | Colorful `scheduler` CLI (box tables, block Gantt charts, metric bars), interactive HTML reports, CSV/JSON export, matplotlib plots, benchmark suite from 10 to 10,000 processes |

## Quick start

Requirements: Linux, CMake ≥ 3.20, GCC ≥ 11 or Clang ≥ 14, and Python 3 with
matplotlib (only for plots). GoogleTest is taken from the system
(`libgtest-dev`) if present; otherwise CMake downloads it.

```bash
cmake -S . -B build && cmake --build build -j
ctest --test-dir build --output-on-failure
```

### The `scheduler` CLI

The workload and settings live in a session file (`./scheduler-session.txt`),
so commands can be issued one at a time:

```bash
S=./build/scheduler
$S create --name P1 --arrival 0 --burst 10 --priority 2
$S create --name P2 --arrival 1 --bursts 4,3,2 --priority 1     # CPU 4, I/O 3, CPU 2
$S create --name P3 --arrival 2 --burst 3 --priority 3
$S algorithm --type rr --quantum 4
$S cores --count 2
$S config --switch-cost 1
$S run --trace          # process table, per-instant trace, Gantt chart, event history, report
$S metrics
$S compare              # every policy on the same workload
$S export --format html # interactive report: open schedule.html in a browser
$S export --format csv  # or CSV for your own tools / scripts/plot_gantt.py
$S deadlock-demo
$S inversion-demo
```

More: `generate --preset mixed --count 100 --seed 7`, `resource --name R1
--instances 1`, `create ... --lock R1@2-6`, `cores --count 4 --per-core
--steal`, `config --deadlock avoid --inheritance on --starvation 500`,
`concurrent --threads 4`. Run `scheduler help` for the full list.

Output is colored when printing to a terminal. Use `--color never` (or set
`NO_COLOR`) for plain text, or `--plain` for ASCII only.

### The HTML report

`scheduler export --format html` writes one self-contained file that opens
in any browser, with no internet connection needed. It has:
- metric cards;
- a zoomable Gantt chart (hover a slice for details, click a process to
  highlight it);
- a chart comparing every algorithm on the same workload;
- a sortable, searchable process table;
- deadlocks and a filterable event log;
- light and dark themes.

Process results and the performance report in the terminal:

![results and performance report](docs/images/cli-report.png)

### Examples and benchmarks

```bash
./build/compare_algorithms 1    # one workload under every policy
./build/multicore_demo          # 1 vs 4 cores, shared vs per-core queues, stealing, threads
./build/deadlock_demo           # detect / terminate / preempt / avoid + priority inversion

cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DSCHED_BUILD_TESTS=OFF && cmake --build build-release
./build-release/run_benchmarks benchmark-results
python3 scripts/plot_benchmarks.py benchmark-results docs/images
```

## Results

All measured; see [`docs/benchmarks.md`](docs/benchmarks.md) for the full
tables and the raw CSV files. A few findings on 10,000 processes (1 core,
switch cost 1, offered load about 0.85):

- SJF has the lowest average wait (230 ticks) but a long tail; **SRTF's
  worst wait reaches 268,331 ticks** because long jobs starve.
- Aging cuts preemptive priority's starved processes from **1,280 to 112**.
- Round Robin with q=4 spends about 24% of the CPU on switches. That turns a
  stable load into overload, and the average wait jumps to 18,044 ticks
  (against 1,152 with q=16).
- On 4 cores, per-core queues with work stealing match a shared queue's
  makespan (13,756 vs 13,779 ticks) with **50 migrations instead of 5,860**.
- The simulator handles 10,000 processes in 35–85 ms per algorithm. An
  optimisation pass made the full 10k suite 1.5× faster (MLFQ 2.8×) with
  bit-for-bit identical results.

![quantum sweep](docs/images/quantum_sweep.png)

## Architecture

```
cli/         scheduler CLI (session file, commands)            ← UI, depends on everything below
events/      SimulationEngine (discrete-event loop), EventQueue
cpu/         CpuCore, Dispatcher, ConcurrentExecutor (threads)
scheduler/   IScheduler + FCFS, SJF/SRTF, RR, Priority, MLQ, MLFQ, PerCore, factory
process/     ProcessControlBlock, ProcessManager, BurstSequence, ProcessSpec
memory/      MemoryManager
resources/   ResourceManager, deadlock detection, Banker's, wait-for graph
metrics/     SimulationResult, summary metrics, text/CSV/JSON reports
workload/    seeded workload generator and presets
```

Policies only rank processes; the engine owns all state changes. So every
policy runs on the identical engine and comparisons are fair. Design
documents:

- [`docs/architecture.md`](docs/architecture.md): modules, interfaces,
  state machine, design decisions
- [`docs/simulation-model.md`](docs/simulation-model.md): event ordering,
  I/O, context switches, multi-core, the threaded mode, metric identities
- [`docs/scheduling-algorithms.md`](docs/scheduling-algorithms.md): every
  policy, tie-breaking, aging
- [`docs/resources-and-deadlocks.md`](docs/resources-and-deadlocks.md):
  memory, resources, deadlocks, priority inheritance
- [`docs/benchmarks.md`](docs/benchmarks.md): measured results

## Testing

222 GoogleTest cases in three binaries (`process_tests`, `scheduler_tests`,
`cli_tests`):

- **Hand-computed schedules** for every policy, including the classic
  Silberschatz examples, simultaneous arrivals, equal priorities, a single
  process, idle gaps, quantum expiry at an arrival, a process arriving
  during a context switch, deadlocks, Banker's, and priority inversion.
- **Property tests** on seeded random workloads across policies, core
  counts, switch costs, affinity, stealing, balancing and deadlock modes:
  work conservation, no process on two cores at once, affinity respected,
  `turnaround = CPU + I/O + waiting`, determinism.
- **Concurrency tests** for the process table, barrier, queue and threaded
  executor, which equals the deterministic engine with one worker.

Every suite passes under AddressSanitizer + UndefinedBehaviorSanitizer and
ThreadSanitizer. Valgrind is clean on the CLI and process suites and on the
deterministic part of the scheduler suite (the randomized and threaded cases
are left to the sanitizers, where they run much faster):

```bash
cmake -S . -B build-asan -DSCHED_ENABLE_ASAN=ON -DSCHED_ENABLE_UBSAN=ON && cmake --build build-asan
cmake -S . -B build-tsan -DSCHED_ENABLE_TSAN=ON && cmake --build build-tsan
valgrind --leak-check=full --error-exitcode=1 ./build/tests/cli_tests
```

The property tests found three real bugs during development, each fixed
with a regression test: an aging/preemption livelock, an I/O-completion
ordering mismatch between the two execution modes, and a core left idle
when a dispatched process blocked on a resource at once.

## Known limitations

- Burst lengths are known to the scheduler (SJF/SRTF use the true next
  burst, not an exponential-average prediction).
- Memory is a capacity counter: no address space, paging or fragmentation.
- Each process has its own I/O device: I/O never queues.
- Deadlock recovery by preemption keeps the victim's CPU progress (no
  rollback to a checkpoint).
- The threaded mode is round robin only and does not model resources.

## Status

All 12 planned phases are complete:

| Phase | Content |
|---|---|
| 1 | Architecture, PCB, process state machine, ProcessManager |
| 2 | Scheduler interface; FCFS, SJF, SRTF, RR, Priority (+aging, starvation detection) |
| 3 | Discrete-event simulation engine with a fixed same-instant order |
| 4 | I/O bursts, WAITING state, I/O completion events |
| 5 | Dispatcher, context-switch cost, simulated register save/restore |
| 6 | Multilevel Queue and MLFQ |
| 7 | Per-core queues, affinity, work stealing, load balancing, threaded mode |
| 8 | Memory, resources, deadlock detection, recovery, Banker's avoidance |
| 9 | Starvation, aging, priority inversion, priority inheritance |
| 10 | Workload generator, benchmark suite, plots |
| 11 | `scheduler` CLI, CSV/JSON export |
| 12 | Hardening (sanitizers, Valgrind), documentation |
| + | Performance pass, colorful CLI, interactive HTML reports |
