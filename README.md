# Process Scheduler Simulator (C++20)

A deterministic, discrete-event simulator of operating-system CPU scheduling:
process life cycle, scheduling policies, multi-core dispatch, context-switch
cost, I/O blocking, deadlock handling and performance analysis. It also has a
separate concurrent mode that uses real threads.

> This is a **simulation** of OS dispatcher behaviour. It does not perform
> hardware context switches, and the scheduling it models is independent of how
> the host OS schedules the simulator's own threads.

See [`docs/architecture.md`](docs/architecture.md) for the full design.

## Status

| Phase | Content | Status |
|---|---|---|
| 1 | Architecture, PCB, process state machine, ProcessManager | ✅ done |
| 2 | Scheduler interface; FCFS, SJF, SRTF, RR, Priority (+aging, starvation detection) | ✅ done |
| 3 | Discrete-event simulation engine with fixed same-instant ordering | ✅ done |
| 4 | I/O bursts, WAITING state, I/O completion events | ✅ done |
| 5 | Dispatcher, context-switch cost, simulated register save/restore | ✅ done |
| 6 | Multilevel Queue (per-queue policies) and MLFQ (allotments, aging, boost) | ✅ done |
| 7 | Per-core queues, CPU affinity, work stealing, load balancing, threaded concurrent mode | ✅ done |
| 8 | Memory admission, multi-instance resources, RAG / wait-for graph, deadlock detection, recovery (terminate / preempt), Banker's avoidance | ✅ done |
| 9 | Starvation detection, aging, priority inversion demo, priority inheritance (with chains) | ✅ done |
| 10 | Seeded workload generator, presets, benchmark suite (10–10,000 processes), plots | ✅ done |
| 11–12 | CLI, documentation polish | in progress |

Benchmark results (all measured, with charts): [`docs/benchmarks.md`](docs/benchmarks.md).

See also [`docs/scheduling-algorithms.md`](docs/scheduling-algorithms.md),
[`docs/simulation-model.md`](docs/simulation-model.md) and
[`docs/resources-and-deadlocks.md`](docs/resources-and-deadlocks.md).

### What Phase 1 provides

- `BurstSequence`: validated `CPU (IO CPU)*` burst lists; zero-length bursts are rejected.
- `ProcessControlBlock`: identity, a strict five-state machine (NEW, READY, RUNNING,
  WAITING, TERMINATED) that rejects illegal transitions, burst cursor, per-state time
  accounting, response/turnaround/waiting time, dispatch/preemption/migration counters,
  core assignment, effective vs base priority, resource holdings and a simulated register
  context.
- `ProcessManager`: thread-safe process table (`std::shared_mutex`), PID assignment,
  admission control (degree of multiprogramming), parent/child trees, cascade or orphan
  termination, lock-free atomic counters. Every operation is all-or-nothing on error.

## Build and test

Requirements: Linux, CMake ≥ 3.20, GCC ≥ 11 or Clang ≥ 14. GoogleTest is taken from the
system (`libgtest-dev`) if present; otherwise CMake downloads it.

```bash
cmake -S . -B build -G Ninja          # or omit -G Ninja to use make
cmake --build build
ctest --test-dir build --output-on-failure
./build/phase1_demo                   # walks two processes through their life cycle
./build/compare_algorithms 1          # same workload under every policy, switch cost 1
./build/multicore_demo                # 1 vs 4 cores, shared vs per-core queues, stealing, threads
./build/deadlock_demo                 # deadlock detect/terminate/preempt/avoid + priority inversion
```

Sanitizer and Valgrind builds:

```bash
cmake -S . -B build-asan -DSCHED_ENABLE_ASAN=ON -DSCHED_ENABLE_UBSAN=ON && cmake --build build-asan
./build-asan/tests/process_tests && ./build-asan/tests/scheduler_tests

cmake -S . -B build-tsan -DSCHED_ENABLE_TSAN=ON && cmake --build build-tsan
./build-tsan/tests/process_tests

valgrind --leak-check=full --error-exitcode=1 ./build/tests/process_tests
```

All test suites pass under the normal, ASan+UBSan and TSan builds.

## Layout

```
include/   public headers by module (common, process, scheduler, cpu, memory, resources, events, metrics)
src/       implementations, same modules (+ cli)
tests/     GoogleTest suites
examples/  runnable demos
docs/      architecture and, in later phases, algorithm/simulation/benchmark notes
benchmarks/, scripts/   added in Phases 10–11
```

Directories for later phases are present but empty. Nothing in them is presented as finished.
