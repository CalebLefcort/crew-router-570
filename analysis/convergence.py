"""Summarize solver traces (solve --trace): how good the best plan was after
each amount of search time, measured in work-minutes behind the final plan.

    .venv/bin/python analysis/convergence.py --seconds 180 results/conv-*.csv
"""

import argparse
import csv
import sys

CHECKPOINTS = [1, 2, 5, 10, 20, 30, 60, 90, 120, 180, 300, 600]


def load(path):
    with open(path) as f:
        return [(float(r["seconds"]), float(r["cost"])) for r in csv.DictReader(f)]


def best_at(trace, t):
    best = None
    for s, c in trace:
        if s <= t:
            best = c
    return best


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seconds", type=float, required=True, help="how long each run searched")
    parser.add_argument("traces", nargs="+")
    args = parser.parse_args()

    traces = {p: load(p) for p in args.traces}
    final = min(c for tr in traces.values() for _, c in tr)  # best plan seen in any run
    width = max(len(p) for p in traces)
    checkpoints = [t for t in CHECKPOINTS if t <= args.seconds]
    print("work-minutes behind the best plan found in any run")
    print(f"{'run':<{width}}  " + "  ".join(f"{t:>5}s" for t in checkpoints))
    for path, tr in traces.items():
        cells = []
        for t in checkpoints:
            b = best_at(tr, t)
            cells.append("    --" if b is None else f"{(b - final) / 60:6.1f}")
        last_change = tr[-1][0] if tr else 0
        print(f"{path:<{width}}  " + "  ".join(cells) + f"   (last improvement at {last_change:.0f} s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
