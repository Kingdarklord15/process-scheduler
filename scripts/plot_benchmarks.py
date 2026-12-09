#!/usr/bin/env python3
"""Plot the CSV files written by run_benchmarks.

    python3 scripts/plot_benchmarks.py benchmark-results [out-dir]

Produces scaling.png, quantum_sweep.png, cores.png and presets.png.
Only reads measured data; nothing is interpolated or estimated.
"""
import csv
import sys
from collections import defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402


def read(path):
    with open(path, newline="") as f:
        return list(csv.DictReader(f))


def short(name):
    return name if len(name) <= 28 else name[:26] + "…"


def plot_scaling(rows, out):
    by_policy = defaultdict(list)
    for r in rows:
        by_policy[r["algorithm"]].append((int(r["processes"]), float(r["avg_waiting"]), float(r["sim_ms"])))
    fig, (a1, a2) = plt.subplots(1, 2, figsize=(13, 5))
    for name, pts in sorted(by_policy.items()):
        pts.sort()
        xs = [p[0] for p in pts]
        a1.plot(xs, [p[1] for p in pts], marker="o", label=short(name))
        a2.plot(xs, [p[2] for p in pts], marker="o", label=short(name))
    a1.set(xscale="log", yscale="log", xlabel="processes", ylabel="average waiting time (ticks)",
           title="Average waiting time (mixed workload, 1 core, switch cost 1)")
    a2.set(xscale="log", yscale="log", xlabel="processes", ylabel="simulation wall time (ms)",
           title="Simulator run time")
    a1.legend(fontsize=7)
    a1.grid(True, which="both", alpha=0.3)
    a2.grid(True, which="both", alpha=0.3)
    fig.tight_layout()
    fig.savefig(out / "scaling.png", dpi=130)


def plot_quantum(rows, out):
    by_cost = defaultdict(list)
    for r in rows:
        q = int(r["policy_spec"].split(":")[1])
        by_cost[int(r["switch_cost"])].append((q, float(r["cpu_utilization"]), float(r["avg_response"])))
    fig, (a1, a2) = plt.subplots(1, 2, figsize=(12, 4.5))
    for cost, pts in sorted(by_cost.items()):
        pts.sort()
        a1.plot([p[0] for p in pts], [p[1] for p in pts], marker="o", label=f"switch cost {cost}")
        a2.plot([p[0] for p in pts], [p[2] for p in pts], marker="o", label=f"switch cost {cost}")
    a1.set(xscale="log", xlabel="Round Robin quantum (ticks)", ylabel="CPU utilization (%)",
           title="Frequent preemption costs utilization")
    a2.set(xscale="log", xlabel="Round Robin quantum (ticks)", ylabel="average response time (ticks)",
           title="…but a long quantum hurts response time")
    for a in (a1, a2):
        a.grid(True, which="both", alpha=0.3)
        a.legend(fontsize=8)
    fig.tight_layout()
    fig.savefig(out / "quantum_sweep.png", dpi=130)


def plot_cores(rows, out):
    by_topo = defaultdict(list)
    for r in rows:
        by_topo[r["workload"]].append((int(r["cores"]), int(r["makespan"]), int(r["migrations"])))
    fig, (a1, a2) = plt.subplots(1, 2, figsize=(12, 4.5))
    for topo, pts in sorted(by_topo.items()):
        pts.sort()
        a1.plot([p[0] for p in pts], [p[1] for p in pts], marker="o", label=topo)
        a2.plot([p[0] for p in pts], [p[2] for p in pts], marker="o", label=topo)
    a1.set(xlabel="cores", ylabel="makespan (ticks)", title="Makespan vs cores (RR q=8, 6x arrival rate)")
    a2.set(xlabel="cores", ylabel="process migrations", title="Migrations by ready-queue topology")
    for a in (a1, a2):
        a.grid(True, alpha=0.3)
        a.legend(fontsize=8)
    fig.tight_layout()
    fig.savefig(out / "cores.png", dpi=130)


def plot_presets(rows, out):
    workloads = sorted({r["workload"] for r in rows})
    policies = list(dict.fromkeys(r["algorithm"] for r in rows))
    value = {(r["workload"], r["algorithm"]): float(r["avg_waiting"]) for r in rows}
    fig, ax = plt.subplots(figsize=(12, 5))
    width = 0.8 / len(policies)
    for i, p in enumerate(policies):
        xs = [w + i * width for w in range(len(workloads))]
        ax.bar(xs, [value[(w, p)] for w in workloads], width, label=short(p))
    ax.set_xticks([w + 0.4 - width / 2 for w in range(len(workloads))], workloads)
    ax.set(ylabel="average waiting time (ticks)", yscale="log",
           title="Average waiting time per preset workload (100 processes, 1 core, switch cost 1)")
    ax.legend(fontsize=7, ncol=2)
    ax.grid(True, axis="y", alpha=0.3)
    fig.tight_layout()
    fig.savefig(out / "presets.png", dpi=130)


def main():
    src = Path(sys.argv[1] if len(sys.argv) > 1 else "benchmark-results")
    out = Path(sys.argv[2]) if len(sys.argv) > 2 else src
    out.mkdir(parents=True, exist_ok=True)
    plot_scaling(read(src / "scaling.csv"), out)
    plot_quantum(read(src / "quantum_sweep.csv"), out)
    plot_cores(read(src / "cores.csv"), out)
    plot_presets(read(src / "presets.csv"), out)
    print(f"plots written to {out}")


if __name__ == "__main__":
    main()
