"""Figures and a short text summary for experiments E1-E6 (E8 and the route map are in plots_extra.py).

    .venv/bin/python analysis/plots.py            # reads results/exp, writes results/plots

Each figure is skipped if its input CSV is missing.
"""

import csv
import os
import statistics as st
from collections import defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

EXP = Path("results/exp")
OUT = Path("results/plots")

# Reference light palette: categorical slots 1-3 in fixed order, recessive chrome.
SERIES = ["#2a78d6", "#eb6834", "#1baf7a"]
INK, INK2, MUTED, GRID, AXIS = "#0b0b0b", "#52514e", "#898781", "#e1e0d9", "#c3c2b7"
L3_MB = 16.0
# Sized for one column of a two-column paper (3.33 in), so text prints at its
# real size. Titles are off by default (the paper's captions carry them);
# PLOT_TITLES=1 puts them back.
FIGSIZE = (3.4, 2.35)
TITLES = os.environ.get("PLOT_TITLES", "0") == "1"
NOTE = 6.5  # annotation font size

plt.rcParams.update({
    "font.family": "sans-serif", "font.size": 8, "axes.titlesize": 9, "axes.labelsize": 8,
    "xtick.labelsize": 7, "ytick.labelsize": 7, "legend.fontsize": 7,
    "axes.edgecolor": AXIS, "axes.labelcolor": INK2, "xtick.color": MUTED, "ytick.color": MUTED,
    "text.color": INK, "axes.grid": True, "grid.color": GRID, "grid.linewidth": 0.8,
    "axes.spines.top": False, "axes.spines.right": False, "figure.dpi": 300, "savefig.bbox": "tight",
    "legend.frameon": False, "lines.linewidth": 1.5, "lines.markersize": 4,
})

summary = []


def rows(name):
    path = EXP / name
    if not path.exists():
        return None
    with open(path) as f:
        return list(csv.DictReader(f))


def amdahl_fit(threads, speedups):
    """Serial fraction f minimizing squared error of S(p) = 1 / (f + (1 - f) / p)."""
    best = (1e9, 0.0)
    for k in range(1001):
        f = k / 1000
        err = sum((1 / (f + (1 - f) / p) - s) ** 2 for p, s in zip(threads, speedups))
        best = min(best, (err, f))
    return best[1]


def finish(fig, ax, name, title):
    if TITLES:
        ax.set_title(title, loc="left", color=INK)
    fig.savefig(OUT / name)
    plt.close(fig)
    print(f"wrote {OUT / name}")


def ideal_line(ax, xs):
    ax.plot(xs, xs, linestyle="--", linewidth=1, color=MUTED, label="ideal (linear)")


def e1():
    curves = {}
    for label, name in [("1 free-flow table", "e1_freeflow.csv"), ("12 hourly tables", "e1_traffic.csv")]:
        r = rows(name)
        if not r:
            continue
        serial = st.median(float(x["seconds"]) for x in r if x["variant"] == "serial")
        by_t = defaultdict(list)
        for x in r:
            if x["variant"] == "parallel" and x["schedule"] == "dynamic":
                by_t[int(x["threads"])].append(float(x["seconds"]))
        ts = sorted(by_t)
        sp = [serial / st.median(by_t[t]) for t in ts]
        static = {int(x["threads"]): float(x["seconds"]) for x in r if x["schedule"] == "static"}
        curves[label] = (ts, sp, serial)
        f = amdahl_fit(ts, sp)
        summary.append(f"E1 {label}: serial {serial:.2f} s; dynamic speedup {sp[-1]:.1f}x on {ts[-1]} threads "
                       f"(efficiency {100 * sp[-1] / ts[-1]:.0f}%); Amdahl serial fraction {f:.3f}"
                       + (f"; static schedule on {ts[-1]} threads {serial / static[ts[-1]]:.1f}x" if ts[-1] in static else ""))
    if not curves:
        return
    fig, ax = plt.subplots(figsize=FIGSIZE)
    allx = sorted({t for ts, _, _ in curves.values() for t in ts})
    ideal_line(ax, allx)
    ends = []
    for (label, (ts, sp, _)), color in zip(curves.items(), SERIES):
        ax.plot(ts, sp, marker="o", color=color, label=label)
        ends.append((sp[-1], ts[-1], color))
    # End labels in each curve's color; the higher curve's label goes above,
    # the lower one's below, so close curves never swap or overlap labels.
    for rank, (v, t, color) in enumerate(sorted(ends, reverse=True)):
        ax.annotate(f"{v:.1f}x", (t, v), textcoords="offset points", xytext=(5, 2 if rank == 0 else -8),
                    color=color, fontsize=NOTE)
    ax.axvline(8, color=AXIS, linewidth=1)
    ax.text(8.3, 0.6, "8 physical cores", color=MUTED, fontsize=NOTE)
    ax.set_xlabel("threads")
    ax.set_ylabel("speedup over serial")
    ax.set_xticks(allx)
    ax.legend(loc="upper left")
    finish(fig, ax, "e1_tables.png", "E1: drive-time tables scale to the 8 cores, then flatten")


def e2():
    r = rows("e2.csv")
    if not r:
        return
    for x in r:
        for k in ("jobs", "crews", "tables", "scheduled", "waiting", "threads"):
            x[k] = int(x[k])
        x["table_mb"] = float(x["table_mb"])
        x["s"] = float(x["seconds_per_step"])
    # 16 threads occupy every virtual CPU and sometimes stall (see e2_edge);
    # speedups are reported at 15 threads when that was measured.
    counts = {x["threads"] for x in r}
    maxt = 15 if 15 in counts else max(counts)

    def med(sel, t):
        v = [x["s"] for x in sel if x["threads"] == t]
        return st.median(v) if v else None

    def speedup(sel):  # median over the repeated rounds
        one, top = med(sel, 1), med(sel, maxt)
        return one / top if one and top else None

    # Speedup vs jobs (15 crews), free-flow vs traffic.
    fig, ax = plt.subplots(figsize=FIGSIZE)
    ends = []
    for (label, tables), color in zip([("free-flow (1 table)", 1), ("traffic (12 tables)", 12)], SERIES):
        sizes = sorted({x["jobs"] for x in r if x["crews"] == 15 and x["tables"] == tables})
        sp = [speedup([x for x in r if x["jobs"] == n and x["crews"] == 15 and x["tables"] == tables]) for n in sizes]
        if not sizes:
            continue
        ax.plot(sizes, sp, marker="o", color=color, label=label)
        ends.append((sp[-1], sizes[-1], color))
        summary.append(f"E2 {label}: speedup on {maxt} threads " + ", ".join(f"{n} jobs {s:.1f}x" for n, s in zip(sizes, sp)))
    ax.set_xscale("log", base=2)
    ax.set_xticks(sorted({x["jobs"] for x in r if x["crews"] == 15}))
    ax.get_xaxis().set_major_formatter(matplotlib.ticker.ScalarFormatter())
    ax.set_xlabel("jobs in the backlog (15 crews)")
    ax.set_ylabel(f"speedup on {maxt} threads")
    for rank, (v, n, color) in enumerate(sorted(ends, reverse=True)):
        ax.annotate(f"{v:.1f}x", (n, v), textcoords="offset points", xytext=(5, 2 if rank == 0 else -8), color=color,
                    fontsize=NOTE)
    ax.legend(loc="upper left")
    finish(fig, ax, "e2_scoring_jobs.png", "E2: move scoring pays off more with more jobs and with traffic")

    # Memory wall: single-thread time per candidate vs table size.
    fig, ax = plt.subplots(figsize=FIGSIZE)
    for (label, tables), color in zip([("free-flow (1 table)", 1), ("traffic (12 tables)", 12)], SERIES):
        sizes = sorted({x["jobs"] for x in r if x["crews"] == 15 and x["tables"] == tables})
        if not sizes:
            continue
        mb, ns = [], []
        for n in sizes:
            sel = [x for x in r if x["jobs"] == n and x["crews"] == 15 and x["tables"] == tables]
            x0 = sel[0]
            # Candidates scored per step: every job against every place it could go.
            candidates = (x0["waiting"] + x0["scheduled"]) * (x0["scheduled"] + x0["crews"])
            mb.append(x0["table_mb"])
            ns.append(1e9 * med(sel, 1) / candidates)
        ax.plot(mb, ns, marker="o", color=color, label=label)
    ax.axvline(L3_MB, color=AXIS, linewidth=1)
    lo, hi = ax.get_ylim()
    ax.text(L3_MB * 1.12, hi - 0.02 * (hi - lo), "L3 (16 MB)", color=MUTED, fontsize=NOTE, va="top")
    ax.set_xscale("log")
    ax.set_xlabel("drive-time table size (MB, log scale)")
    ax.set_ylabel("ns per candidate, 1 thread")
    ax.legend(loc="upper left")
    finish(fig, ax, "e2_memory_wall.png", "E2: cost per candidate as the tables outgrow the cache")

    edge = rows("e2_edge.csv")
    if edge:
        # The same benchmark run twice: on the idle machine (results/exp) and
        # earlier while other programs were busy (results/loaded-run), if kept.
        runs = [("idle machine", edge, SERIES[0])]
        loaded_path = Path("results/loaded-run/e2_edge.csv")
        if loaded_path.exists():
            with open(loaded_path) as f:
                runs.append(("other programs running", list(csv.DictReader(f)), SERIES[1]))
        fig, ax = plt.subplots(figsize=FIGSIZE)
        ts = sorted({int(x["threads"]) for x in edge})
        offsets = [-0.18, 0.18] if len(runs) == 2 else [0.0]
        for (label, data, color), off in zip(runs, offsets):
            by_t = defaultdict(list)
            for x in data:
                by_t[int(x["threads"])].append(1000 * float(x["seconds_per_step"]))
            for i, t in enumerate(ts):
                v = sorted(by_t[t])
                xs = [i + off + (j - (len(v) - 1) / 2) * 0.025 for j in range(len(v))]
                ax.scatter(xs, v, s=9, color=color, edgecolors="none", zorder=3, label=label if i == 0 else None)
            slow = {t: sum(1 for y in by_t[t] if y > 3 * min(by_t[t])) for t in ts if by_t[t]}
            summary.append(f"E2 stalls, {label} (runs over 3x the fastest run at that thread count): "
                           + ", ".join(f"{t} threads {slow[t]}/{len(by_t[t])}" for t in ts if t in slow))
        ax.set_yscale("log")
        ax.yaxis.set_major_locator(matplotlib.ticker.LogLocator(base=10, subs=(1.0, 2.0, 5.0)))
        ax.yaxis.set_major_formatter(matplotlib.ticker.FuncFormatter(lambda y, _: f"{y:g}"))
        ax.yaxis.set_minor_formatter(matplotlib.ticker.NullFormatter())
        ax.set_xticks(range(len(ts)), [str(t) for t in ts])
        ax.set_xlabel("OpenMP threads (16 = every hardware thread)")
        ax.set_ylabel("ms per scoring step (log)")
        ax.grid(axis="x", visible=False)
        ax.legend(loc="upper left", markerscale=1.5)
        finish(fig, ax, "e2_full_subscription.png", "E2: one run per dot, 1,000 jobs with traffic")

    crews = sorted({x["crews"] for x in r if x["jobs"] == 1000})
    if len(crews) > 1:
        parts = []
        for tables in (1, 12):
            sp = [speedup([x for x in r if x["jobs"] == 1000 and x["crews"] == c and x["tables"] == tables]) for c in crews]
            parts.append(f"{tables} table(s): " + ", ".join(f"{c} crews {s:.1f}x" for c, s in zip(crews, sp) if s))
        summary.append(f"E2 crews (1000 jobs, {maxt} threads): " + "; ".join(parts))


def e3():
    r = rows("e3.csv")
    if not r:
        return
    by_seed = defaultdict(dict)
    for x in r:
        by_seed[x["seed"]][x["tag"]] = float(x["cost_wm"])
    order = ["15x1", "5x3", "3x5", "1x15", "16x1", "8x2", "4x4", "2x8", "1x16"]
    tags = [t for t in order if any(t in v for v in by_seed.values())]
    gaps = {t: [v[t] - min(v.values()) for v in by_seed.values() if t in v] for t in tags}
    fig, ax = plt.subplots(figsize=FIGSIZE)
    ax.set_axisbelow(True)  # gridlines behind the bars
    means = [st.mean(gaps[t]) for t in tags]
    lo = [m - min(gaps[t]) for m, t in zip(means, tags)]
    hi = [max(gaps[t]) - m for m, t in zip(means, tags)]
    ax.bar(range(len(tags)), means, width=0.6, color=SERIES[0], yerr=[lo, hi], ecolor=INK2, capsize=3, error_kw={"linewidth": 1})
    ax.set_xticks(range(len(tags)), [t.replace("x", " x ") for t in tags])
    ax.set_xlabel("searches x threads per search")
    ax.set_ylabel("work-min. behind best split")
    ax.grid(axis="x", visible=False)
    secs = r[0]["time_limit_s"]
    finish(fig, ax, "e3_allocation.png", f"E3: how to split 15 threads ({secs} s per run, {len(by_seed)} seed(s))")
    summary.append("E3 mean work-minutes behind the best split: " + ", ".join(f"{t} {m:.0f}" for t, m in zip(tags, means)))


def e4():
    strong = rows("e4_strong.csv")
    if strong:
        by_w = defaultdict(list)
        costs = defaultdict(set)
        busy = defaultdict(list)
        for x in strong:
            by_w[int(x["workers"])].append(float(x["seconds"]))
            costs[x["seed"]].add(round(float(x["cost_wm"]), 3))
            busy[int(x["workers"])].append(float(x["busy_pct"]))
        ws = sorted(by_w)
        t1 = st.median(by_w[ws[0]])
        sp = [t1 / st.median(by_w[w]) for w in ws]
        fig, ax = plt.subplots(figsize=FIGSIZE)
        ideal_line(ax, ws)
        ax.plot(ws, sp, marker="o", color=SERIES[0], label="speedup")
        ax.set_xticks(ws)
        ax.set_xlabel("worker threads")
        ax.set_ylabel("speedup over 1 worker")
        # Share of worker time spent improving pieces; the rest is barrier
        # waiting and the serial split/merge between rounds.
        ax2 = ax.twinx()
        ax2.plot(ws, [st.median(busy[w]) for w in ws], marker="s", linestyle=":", color=SERIES[1], label="workers busy (%)")
        ax2.set_ylim(0, 105)
        ax2.set_ylabel("workers busy (%)", color=SERIES[1])
        ax2.grid(False)
        ax2.spines["right"].set_visible(True)
        h1, l1 = ax.get_legend_handles_labels()
        h2, l2 = ax2.get_legend_handles_labels()
        ax.legend(h1 + h2, l1 + l2, loc="upper center", bbox_to_anchor=(0.5, -0.25), ncol=3)
        finish(fig, ax, "e4_strong.png", "E4: strong scaling of the 15-day decomposition")
        same = all(len(v) == 1 for v in costs.values())
        f = amdahl_fit(ws, sp)
        summary.append(f"E4 strong: 1 worker {t1:.1f} s; " + ", ".join(f"{w} workers {s:.1f}x" for w, s in zip(ws, sp))
                       + f"; Amdahl serial fraction {f:.3f}; plans identical across worker counts: {same}")

    weak = rows("e4_weak.csv")
    if weak:
        by_d = defaultdict(list)
        for x in weak:
            by_d[(int(x["days"]), int(x["workers"]))].append(float(x["seconds"]))
        keys = sorted(by_d)
        t1 = st.median(by_d[keys[0]])
        eff = [t1 / st.median(by_d[k]) for k in keys]
        fig, ax = plt.subplots(figsize=FIGSIZE)
        ax.axhline(1.0, linestyle="--", linewidth=1, color=MUTED, label="ideal (flat)")
        ax.plot([k[1] for k in keys], eff, marker="o", color=SERIES[0], label="decomposition")
        for k, e in zip(keys, eff):
            ax.annotate(f"{k[0]} days", (k[1], e), textcoords="offset points", xytext=(6, 4), color=MUTED, fontsize=NOTE)
        ax.set_xscale("log", base=2)
        ax.set_xticks([k[1] for k in keys])
        ax.get_xaxis().set_major_formatter(matplotlib.ticker.ScalarFormatter())
        ax.set_ylim(0, 1.15)
        ax.set_xlabel("worker threads (2 days, 140 jobs per worker)")
        ax.set_ylabel("weak-scaling efficiency")
        ax.legend(loc="lower left")
        finish(fig, ax, "e4_weak.png", "E4: weak scaling, more weeks with more workers")
        summary.append("E4 weak efficiency: " + ", ".join(f"{k[0]} days/{k[1]} workers {e:.2f}" for k, e in zip(keys, eff)))

    isl = rows("e4_islands.csv")
    if isl and strong:
        # The decomposition's plan is the same for any worker count, so compare
        # against it; the islands get the 16-worker time, then the 1-worker time.
        dec = {x["seed"]: float(x["cost_wm"]) for x in strong if x["workers"] == "16"}
        for tag, what in [("islands-t16", "the 16-worker time"), ("islands-t1", "the 1-worker time")]:
            diffs = [float(x["cost_wm"]) - dec[x["seed"]] for x in isl if x["tag"] == tag and x["seed"] in dec]
            if diffs:
                summary.append(f"E4 whole-plan islands (8x2 threads) given {what}: {st.mean(diffs):.0f} work-minutes "
                               f"worse than the decomposition on average over {len(diffs)} seed(s)")


def e5():
    r = rows("e5.csv")
    if not r:
        return
    # Group by (jobs, time limit, seed); compare each of ours to PyVRP's plan.
    runs = defaultdict(dict)
    for x in r:
        runs[(int(x["jobs"]), round(float(x["time_limit_s"])), x["seed"])][x["tag"]] = float(x["cost_wm"])
    cases = sorted({(n, t) for n, t, _ in runs})
    ours = ["ours-1thread", "ours-15threads"]
    gaps = {tag: [] for tag in ours}
    for n, t in cases:
        for tag in ours:
            d = [v[tag] - v["pyvrp"] for (nn, tt, _), v in runs.items() if (nn, tt) == (n, t) and tag in v and "pyvrp" in v]
            gaps[tag].append(st.mean(d) if d else 0.0)
            if d:
                summary.append(f"E5 {n} jobs, {t} s: {tag} {st.mean(d):+.0f} work-minutes vs PyVRP "
                               f"(negative = ours better; {len(d)} seed(s))")
    fig, ax = plt.subplots(figsize=FIGSIZE)
    ax.set_axisbelow(True)
    width = 0.36
    for i, (tag, color) in enumerate(zip(ours, SERIES)):
        xs = [k + (i - 0.5) * (width + 0.04) for k in range(len(cases))]
        ax.bar(xs, gaps[tag], width=width, color=color, label=tag.replace("ours-", "ours, ").replace("thread", " thread"))
    ax.axhline(0, color=AXIS, linewidth=1)
    # Cases where PyVRP never had a feasible plan (scripts/exp/e5_pyvrp.sh logs them).
    for k, (n, t) in enumerate(cases):
        if not any("pyvrp" in v for (nn, tt, _), v in runs.items() if (nn, tt) == (n, t)):
            ax.text(k, -12, "PyVRP:\nno feasible\nplan", ha="center", va="top", fontsize=NOTE, color=MUTED)
            summary.append(f"E5 {n} jobs, {t} s: PyVRP found no feasible plan in any seed")
    ax.set_xticks(range(len(cases)), [f"{n} jobs\n{t} s" for n, t in cases])
    ax.set_ylabel("cost minus PyVRP's (work-min.)")
    ax.grid(axis="x", visible=False)
    ax.legend(loc="best")
    finish(fig, ax, "e5_pyvrp.png", "E5: plan cost against PyVRP at the same time limit")


def e6():
    r = rows("e6.csv")
    if not r:
        return
    times = defaultdict(list)
    for x in r:
        times[(int(x["jobs"]), int(x["tables"]), int(x["threads"]), int(x["gpu"]))].append(float(x["seconds_per_step"]))
    med = {k: st.median(v) for k, v in times.items()}
    fig, ax = plt.subplots(figsize=FIGSIZE)
    ax.axhline(1.0, linestyle="--", linewidth=1, color=MUTED, label="same speed as 15 CPU threads")
    for (label, tables), color in zip([("free-flow (1 table)", 1), ("traffic (12 tables)", 12)], SERIES):
        sizes = sorted({k[0] for k in med if k[1] == tables and (k[0], tables, 15, 1) in med and (k[0], tables, 15, 0) in med})
        if not sizes:
            continue
        sp = [med[(n, tables, 15, 0)] / med[(n, tables, 15, 1)] for n in sizes]
        ax.plot(sizes, sp, marker="o", color=color, label=label)
        ax.annotate(f"{sp[-1]:.1f}x", (sizes[-1], sp[-1]), textcoords="offset points", xytext=(5, -3), color=color,
                    fontsize=NOTE)
        summary.append(f"E6 GPU + 15 CPU threads vs 15 CPU threads, {label}: "
                       + ", ".join(f"{n} jobs {s:.1f}x ({1000 * med[(n, tables, 15, 1)]:.2f} ms vs "
                                   f"{1000 * med[(n, tables, 15, 0)]:.2f} ms)" for n, s in zip(sizes, sp)))
    ax.set_xscale("log", base=2)
    ax.set_xticks(sorted({k[0] for k in med}))
    ax.get_xaxis().set_major_formatter(matplotlib.ticker.ScalarFormatter())
    ax.set_xlabel("jobs in the backlog (15 crews)")
    ax.set_ylabel("speedup of one scoring step")
    ax.legend(loc="upper left")
    finish(fig, ax, "e6_gpu.png", "E6: the GPU pays off once there are thousands of jobs")


def policy_label(tag):
    if tag.startswith("solver-"):
        return f"solver, {tag[len('solver-'):-1]} s a night"
    return {"greedy-oldest": "oldest first", "nearest": "nearest first"}.get(tag, tag)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    e1()
    e2()
    e3()
    e4()
    e5()
    e6()
    text = "\n".join(summary) + "\n"
    (OUT / "summary.txt").write_text(text)
    print(text, end="")


if __name__ == "__main__":
    main()
