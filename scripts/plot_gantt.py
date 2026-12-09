#!/usr/bin/env python3
"""Draw a Gantt chart from a gantt CSV written by `scheduler export --format csv`.

    python3 scripts/plot_gantt.py gantt.csv [out.png]
"""
import csv
import sys
from collections import defaultdict

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402


def main():
    src = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) > 2 else src.rsplit(".", 1)[0] + ".png"
    rows = list(csv.DictReader(open(src, newline="")))
    if not rows:
        sys.exit("empty gantt file")
    cores = sorted({int(r["core"]) for r in rows})
    names = list(dict.fromkeys(r["name"] for r in rows if r["kind"] == "run"))
    cmap = plt.get_cmap("tab20")
    colour = {n: cmap(i % 20) for i, n in enumerate(names)}
    end = max(int(r["end"]) for r in rows)
    fig, ax = plt.subplots(figsize=(max(8, min(24, end / 4)), 1.2 + 0.7 * len(cores)))
    for r in rows:
        c, s, e = int(r["core"]), int(r["start"]), int(r["end"])
        if r["kind"] == "switch":
            ax.barh(c, e - s, left=s, color="lightgrey", hatch="///", edgecolor="grey", height=0.6)
        else:
            ax.barh(c, e - s, left=s, color=colour[r["name"]], edgecolor="black", height=0.6)
            if e - s >= max(1, end / 60):
                ax.text(s + (e - s) / 2, c, r["name"], ha="center", va="center", fontsize=8)
    ax.set_yticks(cores, [f"core {c}" for c in cores])
    ax.invert_yaxis()
    ax.set(xlabel="time (ticks)", title=f"Gantt chart: {rows[0]['algorithm']}  (hatched = context switch)")
    ax.grid(True, axis="x", alpha=0.3)
    fig.tight_layout()
    fig.savefig(out, dpi=130)
    print(f"wrote {out}")


if __name__ == "__main__":
    main()
