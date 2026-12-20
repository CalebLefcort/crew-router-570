"""Figures for E8 and a static route map, for the report.

    .venv/bin/python analysis/plots_extra.py [--plan results/plan-day1.csv --instance data/exp/jobs1000.csv]

Reads results/exp/e8_*.csv and writes results/plots/e8_*.png, plus
results/plots/route_map.png when --plan is given (one day of a plan drawn on
the project's road network, legs following the fastest roads).
"""

import argparse
import csv
import statistics as st
import sys
from collections import defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "data_prep"))
import plots  # noqa: E402  (shared style, rows(), finish())
from crew_io import load_graph, load_instance  # noqa: E402
from route_map import road_paths  # noqa: E402

OUT = plots.OUT
SERIES, MUTED, INK2 = plots.SERIES, plots.MUTED, plots.INK2


def e8_traffic():
    r = plots.rows("e8_traffic.csv")
    if not r:
        return
    ff = [x for x in r if x["planned_with"] == "free-flow"]
    tr = [x for x in r if x["planned_with"] == "traffic"]
    med = lambda xs, k: st.median(float(x[k]) for x in xs)  # noqa: E731
    fig, ax = plt.subplots(figsize=plots.FIGSIZE)
    labels = ["as planned", "driven in traffic"]
    xs = range(len(labels))
    w = 0.38
    a = [med(ff, "drive_planned_h"), med(ff, "drive_actual_h")]
    b = [med(tr, "drive_planned_h"), med(tr, "drive_actual_h")]
    ax.bar([x - w / 2 for x in xs], a, w, color=SERIES[1], label="planned ignoring traffic")
    ax.bar([x + w / 2 for x in xs], b, w, color=SERIES[0], label="planned with traffic")
    for x, v in zip(xs, a):
        ax.annotate(f"{v:.1f} h", (x - w / 2, v), textcoords="offset points", xytext=(0, 3), ha="center", fontsize=plots.NOTE)
    for x, v in zip(xs, b):
        ax.annotate(f"{v:.1f} h", (x + w / 2, v), textcoords="offset points", xytext=(0, 3), ha="center", fontsize=plots.NOTE)
    ax.set_xticks(list(xs), labels)
    ax.set_ylabel("driving hours (15 crews, 1 day)")
    ax.set_ylim(0, max(a + b) * 1.35)
    ax.annotate(f"{med(ff, 'late_crews'):.0f} of 15 crews late,\nworst by {med(ff, 'worst_late_min'):.0f} min",
                (1 - w / 2, a[1]), textcoords="offset points", xytext=(0, 16), ha="center", fontsize=plots.NOTE, color=INK2)
    ax.legend(loc="upper center", bbox_to_anchor=(0.5, -0.14), ncol=2)
    plots.finish(fig, ax, "e8_traffic.png", "E8: the cost of planning without traffic")
    plots.summary.append(
        f"E8 traffic ({len(ff)} seeds, medians): planned free-flow -> {med(ff, 'late_crews'):.0f} of 15 crews late, "
        f"worst {med(ff, 'worst_late_min'):.1f} min; driving {med(ff, 'drive_planned_h'):.1f} h planned vs "
        f"{med(ff, 'drive_actual_h'):.1f} h in traffic; working {med(ff, 'working_pct'):.1f}% (as planned), "
        f"{med(ff, 'scheduled'):.0f} jobs. Planned in traffic: 0 late, driving {med(tr, 'drive_actual_h'):.1f} h, "
        f"working {med(tr, 'working_pct'):.1f}%, {med(tr, 'scheduled'):.0f} jobs")


def e8_lambda():
    r = plots.rows("e8_lambda.csv")
    if not r:
        return
    by = defaultdict(list)
    for x in r:
        by[float(x["lambda"])].append(x)
    lams = sorted(by)
    med = lambda lam, k: st.median(float(x[k]) for x in by[lam])  # noqa: E731
    fig, ax = plt.subplots(figsize=plots.FIGSIZE)
    pos = list(range(len(lams)))
    ax.plot(pos, [med(l, "working_pct") for l in lams], marker="o", color=SERIES[0], label="working %")
    ax.plot(pos, [med(l, "driving_pct") for l in lams], marker="s", color=SERIES[1], label="driving %")
    ax.set_xticks(pos, [f"{l:g}" for l in lams])
    ax.set_xlabel("priority per day waited, lambda (work-minutes)")
    ax.set_ylabel("share of crew time (%)")
    ax2 = ax.twinx()
    ax2.plot(pos, [med(l, "wait_done_avg") for l in lams], marker="^", color=SERIES[2], label="days waited, jobs done")
    ax2.set_ylabel("days waited (jobs done)", color=SERIES[2])
    ax2.grid(False)
    ax2.spines["right"].set_visible(True)
    h1, l1 = ax.get_legend_handles_labels()
    h2, l2 = ax2.get_legend_handles_labels()
    ax.legend(h1 + h2, l1 + l2, loc="upper center", bbox_to_anchor=(0.5, -0.25), ncol=3)
    plots.finish(fig, ax, "e8_lambda.png", "E8: priority for waiting jobs vs. driving")
    plots.summary.append("E8 lambda (medians): " + "; ".join(
        f"lambda {l:g}: working {med(l, 'working_pct'):.1f}%, driving {med(l, 'driving_pct'):.1f}%, "
        f"wait done {med(l, 'wait_done_avg'):.1f} d, scheduled {med(l, 'scheduled'):.0f}" for l in lams))


def route_map(plan_csv, instance_csv, graph_path, day="1"):
    routes = defaultdict(list)
    yard = None
    with open(plan_csv) as f:
        for r in csv.DictReader(f):
            if r["day"] != day:
                continue
            routes[int(r["crew"])].append((int(r["stop"]), int(r["point"]), float(r["lat"]), float(r["lon"]), r["kind"]))
            if r["kind"] == "yard":
                yard = (float(r["lat"]), float(r["lon"]))
    g = load_graph(graph_path)
    _, points = load_instance(instance_csv)
    node = [p["node"] for p in points]
    legs = set()
    for stops in routes.values():
        stops.sort()
        for a, b in zip(stops, stops[1:]):
            legs.add((node[a[1]], node[b[1]]))
    paths = road_paths(g, legs)

    fig, ax = plt.subplots(figsize=(3.4, 3.9))
    import numpy as np
    n = len(g["lat"])
    src = np.repeat(np.arange(n), np.diff(g["offsets"]))
    dst = g["targets"].astype(np.int64)
    from matplotlib.collections import LineCollection
    for c, (lw, col) in enumerate([(0.9, "#bdbbb3"), (0.7, "#cfcdc6"), (0.5, "#dddbd4"), (0.35, "#e6e4de")]):
        sel = (g["road_class"] == c) & (src < dst)
        segs = np.stack([np.stack([g["lon"][src[sel]], g["lat"][src[sel]]], 1),
                         np.stack([g["lon"][dst[sel]], g["lat"][dst[sel]]], 1)], 1)
        ax.add_collection(LineCollection(segs, linewidths=lw, colors=col, zorder=1))
    cmap = plt.get_cmap("tab20")
    lats, lons = [], []
    for k, (crew, stops) in enumerate(sorted(routes.items())):
        color = cmap(k % 20)
        for a, b in zip(stops, stops[1:]):
            p = paths.get((node[a[1]], node[b[1]]), [])
            if p:
                ax.plot([q[1] for q in p], [q[0] for q in p], color=color, linewidth=0.9, zorder=3)
        jobs = [s for s in stops if s[4] == "job"]
        ax.scatter([s[3] for s in jobs], [s[2] for s in jobs], s=4, color=color, zorder=4, edgecolors="white",
                   linewidths=0.3)
        lats += [s[2] for s in stops]
        lons += [s[3] for s in stops]
    ax.scatter([yard[1]], [yard[0]], marker="s", s=18, color="black", zorder=5, label="yard")
    pad = 0.03
    ax.set_xlim(min(lons) - pad, max(lons) + pad)
    ax.set_ylim(min(lats) - pad, max(lats) + pad)
    ax.set_aspect(1 / np.cos(np.radians(47.6)))
    ax.set_xticks([])
    ax.set_yticks([])
    ax.grid(False)
    for s in ax.spines.values():
        s.set_visible(False)
    ax.legend(loc="lower left")
    njobs = sum(1 for st_ in routes.values() for s in st_ if s[4] == "job")
    plots.finish(fig, ax, "route_map.png", f"Day {day}: {len(routes)} crews, {njobs} jobs")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--plan")
    ap.add_argument("--instance")
    ap.add_argument("--graph", default="data/seattle-metro.graph")
    args = ap.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    e8_traffic()
    e8_lambda()
    if args.plan:
        route_map(args.plan, args.instance, args.graph)
    text = "\n".join(plots.summary) + "\n"
    (OUT / "summary_extra.txt").write_text(text)
    print(text, end="")


if __name__ == "__main__":
    main()
