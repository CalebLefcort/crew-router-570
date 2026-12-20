"""Summarize scripts/budget_runs.sh: plan quality for each time budget on one
core versus the whole machine, and how long the whole machine needs to match
each single-core result.

    .venv/bin/python analysis/budget_summary.py
"""

import csv
import re
import sys
from pathlib import Path

DIR = Path("results/budget")
LOG = Path("results/budget_run.log")


def load(path):
    with open(path) as f:
        return [(float(r["seconds"]), float(r["cost"])) for r in csv.DictReader(f)]


def time_to_reach(trace, target):
    for s, c in trace:
        if c <= target + 1e-6:
            return s
    return None


def run_summaries():
    """(variant, seconds) -> (jobs, working %, billed h, driving h) from the log."""
    out, key = {}, None
    for line in LOG.read_text().splitlines():
        m = re.match(r"=== (\d+) s on (1 core|8 islands)", line)
        if m:
            key = ("serial" if m.group(2) == "1 core" else "parallel", int(m.group(1)))
        m = re.match(r"scheduled (\d+) of", line)
        if m and key:
            jobs = int(m.group(1))
        m = re.match(r"crew time: working ([\d.]+)%.*\(([\d.]+) h billed, ([\d.]+) h driving\)", line)
        if m and key:
            out[key] = (jobs, float(m.group(1)), float(m.group(2)), float(m.group(3)))
    return out


def main() -> int:
    traces = {}
    for p in sorted(DIR.glob("*.csv")):
        variant, secs = p.stem.split("-")
        traces[(variant, int(secs.rstrip("s")))] = load(p)
    if not traces:
        print("no results in results/budget yet")
        return 1
    best = min(c for tr in traces.values() for _, c in tr)
    info = run_summaries()

    print("budget  machine        behind best  jobs  working  billed   driving")
    for (variant, secs) in sorted(traces, key=lambda k: (k[1], k[0] != "serial")):
        tr = traces[(variant, secs)]
        jobs, work, billed, drive = info.get((variant, secs), (0, 0.0, 0.0, 0.0))
        name = "1 core" if variant == "serial" else "whole machine"
        print(f"{secs / 60:4.0f} min {name:<14} {(tr[-1][1] - best) / 60:8.1f} wm  {jobs:4d}  {work:6.1f}%"
              f"  {billed:6.1f} h  {drive:5.1f} h")

    print("\nhow long the whole machine took to match each 1-core result (in its own run of the same length):")
    for (variant, secs), tr in sorted(traces.items()):
        if variant != "serial" or ("parallel", secs) not in traces:
            continue
        t = time_to_reach(traces[("parallel", secs)], tr[-1][1])
        when = f"{t:.0f} s" if t is not None else "never"
        speed = f" ({secs / t:.1f}x faster)" if t else ""
        print(f"  1 core after {secs / 60:.0f} min -> whole machine matched it at {when}{speed}")
    print("\n'wm' = work-minutes of cost behind the best plan found in any run")
    return 0


if __name__ == "__main__":
    sys.exit(main())
