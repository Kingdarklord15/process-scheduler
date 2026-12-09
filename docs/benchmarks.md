# Benchmarks

Every number on this page comes from running `run_benchmarks` (Release
build) on the machine below. The raw CSV files and console output are in
[`benchmark-data/`](benchmark-data/), and the charts are drawn from those
files by `scripts/plot_benchmarks.py`. Nothing is estimated.

- Host: Intel Xeon @ 2.30 GHz, 2 vCPUs, Linux, GCC 13.3, `-O3` (CMake Release)
- Workload seed: 2026. Generator: `presetWorkload` (see `src/workload/`)
- Unless stated: 1 core, context-switch cost 1 tick, starvation threshold
  1,000 ticks

Reproduce:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DSCHED_BUILD_TESTS=OFF
cmake --build build-release
./build-release/run_benchmarks benchmark-results
python3 scripts/plot_benchmarks.py benchmark-results docs/images
```

Simulated results (schedules, waits, utilization) are deterministic and will
be identical on any machine. Only the wall-clock `sim ms` column depends on
the host.

## 1. Scaling: 10 to 10,000 processes

The "mixed" workload: 70% interactive processes (2–6 short CPU bursts with
I/O) and 30% batch processes (1–2 long CPU bursts), with an offered load of
about 0.85 on one core.

![scaling](images/scaling.png)

**1,000 processes**

| Policy | Sim time (ms) | Avg wait | Avg turnaround | Avg response | CPU % | Switches | Max wait | Starved (>1000) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| FCFS | 5.0 | 662.2 | 706.0 | 208.2 | 84.6 | 3,222 | 2,501 | 0 |
| SJF | 4.0 | 221.4 | 265.2 | 123.5 | 84.6 | 3,218 | 7,113 | 41 |
| SRTF | 5.4 | 417.4 | 461.2 | 246.0 | 82.0 | 5,023 | 23,469 | 71 |
| RR(q=4) | 6.6 | 2,394.9 | 2,438.7 | 322.0 | 75.8 | 7,401 | 10,192 | 0 |
| RR(q=16) | 4.4 | 759.2 | 803.0 | 193.6 | 83.9 | 3,921 | 2,313 | 0 |
| Priority(non-preemptive) | 4.1 | 495.3 | 539.1 | 304.3 | 84.5 | 3,228 | 9,055 | 98 |
| Priority(preemptive) | 5.4 | 833.7 | 877.5 | 372.2 | 83.1 | 4,644 | 14,361 | 129 |
| Priority(preemptive, aging=20) | 7.8 | 710.4 | 754.2 | 220.0 | 84.3 | 3,701 | 2,608 | 0 |
| MLFQ(q=4/8/16/FCFS, boost=200) | 6.4 | 2,348.4 | 2,392.2 | 258.7 | 75.8 | 7,393 | 10,344 | 0 |
| MLQ[system:RR(q=2) > interactive:RR(q=8) > batch:FCFS] | 4.9 | 606.6 | 650.4 | 93.9 | 82.5 | 4,842 | 7,236 | 6 |

**10,000 processes**

| Policy | Sim time (ms) | Avg wait | Avg turnaround | Avg response | CPU % | Switches | Max wait | Starved (>1000) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| FCFS | 49.4 | 727.3 | 770.3 | 228.9 | 83.8 | 32,025 | 4,975 | 102 |
| SJF | 42.8 | 229.7 | 272.7 | 143.3 | 83.8 | 32,009 | 36,097 | 294 |
| SRTF | 63.7 | 1,596.7 | 1,639.7 | 1,004.6 | 81.7 | 50,164 | 268,331 | 606 |
| RR(q=4) | 62.5 | 18,044.4 | 18,087.4 | 2,473.4 | 75.6 | 72,234 | 94,035 | 8,594 |
| RR(q=16) | 37.1 | 1,152.5 | 1,195.4 | 296.0 | 83.4 | 38,482 | 6,174 | 158 |
| Priority(non-preemptive) | 34.5 | 609.0 | 652.0 | 299.5 | 83.8 | 32,045 | 35,080 | 781 |
| Priority(preemptive) | 43.3 | 2,856.2 | 2,899.2 | 825.2 | 82.7 | 46,753 | 99,665 | 1,280 |
| Priority(preemptive, aging=20) | 68.1 | 809.7 | 852.7 | 248.7 | 83.7 | 36,848 | 5,278 | 112 |
| MLFQ(q=4/8/16/FCFS, boost=200) | 84.8 | 18,009.9 | 18,052.8 | 2,411.5 | 75.6 | 72,244 | 94,806 | 8,610 |
| MLQ[system:RR(q=2) > interactive:RR(q=8) > batch:FCFS] | 75.1 | 2,192.0 | 2,234.9 | 351.5 | 82.3 | 48,034 | 36,806 | 2,276 |

What the data shows:

- **SJF has the lowest average wait** (the provably optimal policy for that
  metric) **but a long tail**: at 10k its worst wait is about 36k ticks, while
  FCFS's is about 5k. **SRTF's worst wait is 268k ticks**: long jobs starve
  while short ones keep arriving.
- **Aging works.** Preemptive priority leaves 1,280 processes over the
  starvation threshold. Adding aging (every 20 ticks) cuts that to 112, and
  the worst wait drops from 99,665 to 5,278 ticks.
- **Context-switch overhead can tip a stable system into overload.** RR
  with q=4 spends about 24% of the CPU on switches (utilization 75.6% vs
  about 84% for the others). The offered load of 0.85 becomes more than the
  CPU can serve, so the queue grows: the average wait jumps to 18,044 ticks
  at 10k, against 1,152 with q=16. MLFQ's top level uses q=4 and inherits
  the same problem.
- **MLFQ and RR give the best response time** at small scale. MLQ gives its
  system/interactive queues fast response at the cost of batch processes
  (2,276 starved at 10k).

**Simulator run time (ms)** grows close to linearly in the number of
processes:

| Policy | 10 | 100 | 1,000 | 10,000 |
|---|---:|---:|---:|---:|
| FCFS | 0.06 | 0.38 | 5.02 | 49.36 |
| SJF | 0.03 | 0.25 | 3.99 | 42.80 |
| SRTF | 0.03 | 0.32 | 5.41 | 63.70 |
| RR(q=4) | 0.04 | 0.44 | 6.64 | 62.54 |
| RR(q=16) | 0.03 | 0.27 | 4.40 | 37.14 |
| Priority(non-preemptive) | 0.03 | 0.31 | 4.08 | 34.48 |
| Priority(preemptive) | 0.03 | 0.50 | 5.40 | 43.27 |
| Priority(preemptive, aging=20) | 0.04 | 0.87 | 7.80 | 68.11 |
| MLFQ(q=4/8/16/FCFS, boost=200) | 0.05 | 0.82 | 6.37 | 84.80 |
| MLQ[system:RR(q=2) > interactive:RR(q=8) > batch:FCFS] | 0.05 | 0.61 | 4.85 | 75.10 |

An engine optimisation pass (O(1) PID lookup instead of a tree map, no
locking in the single-threaded engine, PID-indexed ready sets, no string
copies, and MLFQ boosts that splice queues instead of re-inserting every
process) cut the 10,000-process suite from 859 ms to 561 ms (1.5×), and MLFQ
from 236 ms to 85 ms (2.8×). Every simulated result stayed bit-for-bit
identical; only the wall-clock column changed.

## 2. Round Robin quantum vs context-switch cost

"cpu-bound" workload (500 processes, one long CPU burst each, offered load
about 0.9).

![quantum sweep](images/quantum_sweep.png)

| Quantum | CPU % (cost 0) | CPU % (cost 1) | CPU % (cost 2) | CPU % (cost 5) | Switches | Avg response (cost 0) |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 95.1 | 50.0 | 33.4 | 16.7 | 20,328 | 10.2 |
| 2 | 95.1 | 66.4 | 49.7 | 28.3 | 10,305 | 20.5 |
| 4 | 95.1 | 79.4 | 65.9 | 43.6 | 5,265 | 39.9 |
| 8 | 95.1 | 87.9 | 78.6 | 59.5 | 2,765 | 74.5 |
| 16 | 95.1 | 92.8 | 86.9 | 72.8 | 1,513 | 129.8 |
| 32 | 95.1 | 95.1 | 91.8 | 82.1 | 881 | 201.4 |
| 64 | 95.1 | 95.1 | 94.6 | 88.3 | 531 | 260.6 |

With free switches, utilization does not depend on the quantum (95.1%, the
rest is idle time between arrivals). Every tick of switch cost makes small
quanta expensive. With a 1-tick switch and q=1, **half** the CPU goes to
switching. Response time grows with the quantum when switches are free
(10 → 261 ticks from q=1 to q=64). Once switches cost time, small quanta
overload the system and response time gets worse too. This is the classic
reason to keep the quantum well above the switch cost.

## 3. Cores and ready-queue topology

"mixed" workload with arrivals compressed 6× (offered load about 5 on one
core), RR q=8, switch cost 1, 2,000 processes.

![cores](images/cores.png)

| Cores | Ready queues | Makespan | CPU % | Avg wait | Migrations |
|---:|---|---:|---:|---:|---:|
| 1 | shared | 55,020 | 82.1 | 31,692.7 | 0 |
| 2 | shared | 27,523 | 82.1 | 12,840.9 | 4,040 |
| 2 | per-core | 27,575 | 81.9 | 12,843.8 | 0 |
| 2 | per-core+steal | 27,510 | 82.1 | 12,843.4 | 12 |
| 4 | shared | 13,779 | 82.0 | 3,436.0 | 5,860 |
| 4 | per-core | 14,141 | 79.9 | 3,442.9 | 0 |
| 4 | per-core+steal | 13,756 | 82.1 | 3,428.2 | 50 |
| 8 | shared | 8,834 | 63.9 | 11.7 | 5,860 |
| 8 | per-core | 8,856 | 63.8 | 24.2 | 0 |
| 8 | per-core+steal | 8,834 | 63.9 | 10.5 | 2,969 |

- Makespan halves with each doubling of cores up to 4 (55,020 → 27,523 →
  13,779). At 8 cores the system is no longer saturated (63.9% busy).
- A **shared queue** balances perfectly but migrates processes constantly
  (5,860 migrations at 4 cores).
- **Per-core queues** never migrate but go out of balance: 4 cores take
  362 ticks longer and average 80% utilization instead of 82%.
- **Per-core + work stealing** gets the best of both: the shortest (or equal
  shortest) makespan at every core count, with only 12–50 migrations at 2–4 cores. At 8 cores,
  where cores are often idle, stealing is frequent (2,969 migrations).

## 4. Preset workloads

All policies on six workloads of 100 processes (`presets.csv`):

![presets](images/presets.png)

The convoy workload (one 200-tick job arriving first, then many short ones)
shows the convoy effect. The non-preemptive policies suffer because the
big job is already running when the short ones arrive (average wait: FCFS
316, SJF 287). The preemptive ones avoid it (SRTF 98, RR q=4 134).
