"""How long a run took to match another run's final plan.

    .venv/bin/python analysis/time_to_match.py BASELINE.csv OTHER.csv [OTHER.csv ...]

Each CSV is a solve --trace file. For every OTHER run, prints when its best
plan first became at least as good as BASELINE's final plan, and the speedup
relative to the baseline's own run length.
"""

import csv
import sys


def load(path):
    with open(path) as f:
        return [(float(r["seconds"]), float(r["cost"])) for r in csv.DictReader(f)]


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    base = load(sys.argv[1])
    target, base_end = base[-1][1], base[-1][0]
    print(f"baseline {sys.argv[1]}: final cost {target / 60:.1f} work-minutes, last improvement at {base_end:.1f} s")
    for path in sys.argv[2:]:
        tr = load(path)
        t = next((s for s, c in tr if c <= target + 1e-6), None)
        final = tr[-1][1] - target
        if t is None:
            print(f"{path}: never matched it (finished {final / 60:.1f} work-minutes behind)")
        else:
            print(f"{path}: matched it at {t:.1f} s; finished {-final / 60:.1f} work-minutes ahead")
    return 0


if __name__ == "__main__":
    sys.exit(main())
