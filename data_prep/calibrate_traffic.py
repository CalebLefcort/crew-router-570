"""Turn WSDOT travel times recorded by collect_wsdot.py into a traffic profile
for build_matrix --traffic.

    .venv/bin/python data_prep/calibrate_traffic.py data/wsdot/travel_times.csv --out data_prep/traffic_measured.csv
    .venv/bin/python data_prep/calibrate_traffic.py --selftest

How it works:
  1. Only weekday polls are used (crews work weekdays).
  2. Each WSDOT route's free-flow time is its 5th-percentile travel time over
     all polls, which in practice means the late-night times.
  3. For each hour of the day, a route's factor is free-flow time / median
     travel time in that hour (1.0 = no slowdown). The freeway factor for the
     hour is the distance-weighted median over routes.
  4. WSDOT only measures freeways, so the other road classes keep the shape of
     the assumed profile, with their slowdown scaled by how much the measured
     freeway slowdown differs from the assumed one in the same hour.
Hours with too few polls keep the assumed values. The output says which
numbers are measured and which are derived.
"""

import argparse
import csv
import random
import statistics as st
import sys
from collections import defaultdict
from datetime import datetime, timedelta
from pathlib import Path

CLASSES = ["motorway", "trunk", "primary", "secondary", "tertiary", "local"]
ASSUMED = Path(__file__).resolve().parent / "traffic_assumed.csv"
MIN_POLLS_PER_HOUR = 5


def load_profile(path):
    rows = [line for line in open(path) if line.strip() and not line.startswith("#")]
    return {int(r["hour"]): [float(r[c]) for c in CLASSES] for r in csv.DictReader(rows)}


def weighted_median(values, weights):
    pairs = sorted(zip(values, weights))
    half, acc = sum(weights) / 2, 0.0
    for v, w in pairs:
        acc += w
        if acc >= half:
            return v
    return pairs[-1][0]


def calibrate(polls, assumed):
    """polls: list of (datetime, route_id, distance_mi, minutes). Returns (profile, notes)."""
    by_route = defaultdict(list)
    for t, route, dist, minutes in polls:
        if t.weekday() < 5 and minutes > 0:
            by_route[route].append((t, dist, minutes))

    hour_factors = defaultdict(lambda: ([], []))  # hour -> (factors, weights)
    for route, obs in by_route.items():
        times = sorted(m for _, _, m in obs)
        free = times[max(0, int(0.05 * (len(times) - 1)))]
        dist = st.median(d for _, d, _ in obs) or 1.0
        per_hour = defaultdict(list)
        for t, _, m in obs:
            per_hour[t.hour].append(m)
        for hour, ms in per_hour.items():
            if len(ms) >= MIN_POLLS_PER_HOUR:
                f, w = hour_factors[hour]
                f.append(min(1.0, free / st.median(ms)))
                w.append(dist)

    profile, notes = {}, []
    for hour, assumed_row in sorted(assumed.items()):
        f, w = hour_factors.get(hour, ([], []))
        if not f:
            profile[hour] = assumed_row
            notes.append(f"{hour:02d}:00 not enough data, assumed values kept")
            continue
        measured = weighted_median(f, w)
        assumed_slow = 1.0 - assumed_row[0]
        scale = (1.0 - measured) / assumed_slow if assumed_slow > 1e-9 else 1.0
        row = [measured] + [max(0.05, min(1.0, 1.0 - (1.0 - a) * scale)) for a in assumed_row[1:]]
        profile[hour] = row
        notes.append(f"{hour:02d}:00 freeway factor {measured:.2f} measured on {len(f)} routes "
                     f"(assumed {assumed_row[0]:.2f}); other classes scaled x{scale:.2f}")
    return profile, notes, len(by_route)


def write_profile(path, profile, notes, source):
    with open(path, "w") as f:
        f.write("# Weekday traffic for the Seattle area, calibrated from WSDOT travel times.\n")
        f.write(f"# Source: {source}\n")
        f.write("# Motorway factors are measured; the other classes are the assumed profile's shape,\n")
        f.write("# scaled to match the measured freeway slowdown in each hour.\n")
        for n in notes:
            f.write(f"#   {n}\n")
        f.write("hour," + ",".join(CLASSES) + "\n")
        for hour, row in sorted(profile.items()):
            f.write(f"{hour}," + ",".join(f"{x:.2f}" for x in row) + "\n")


def read_polls(path):
    polls = []
    with open(path) as f:
        for r in csv.DictReader(f):
            try:
                polls.append((datetime.fromisoformat(r["polled_at"]), r["route_id"], float(r["distance_mi"] or 0),
                              float(r["current_min"] or 0)))
            except (ValueError, KeyError):
                continue
    return polls


def selftest(out=None):
    """Synthetic polls with known slowdowns; the calibration must recover them.
    With `out`, also writes the recovered profile there (to check the format)."""
    rng = random.Random(1)
    true = {h: (0.5 if h in (7, 8, 16, 17) else 0.9) for h in range(24)}
    polls, start = [], datetime(2026, 11, 2)  # a Monday
    for route in range(12):
        free, dist = rng.uniform(8, 40), rng.uniform(5, 25)
        for k in range(14 * 24 * 12):  # two weeks, every 5 minutes
            t = start + timedelta(minutes=5 * k)
            factor = true[t.hour] if 5 <= t.hour < 21 else 1.0
            polls.append((t, str(route), dist, free / factor * rng.uniform(0.97, 1.03)))
    assumed = load_profile(ASSUMED)
    profile, notes, routes = calibrate(polls, assumed)
    if out:
        write_profile(out, profile, notes, "synthetic self-test data")
    worst = max(abs(profile[h][0] - true[h]) for h in profile)
    ok = routes == 12 and worst < 0.05 and all(0.05 <= x <= 1.0 for row in profile.values() for x in row)
    print(f"selftest: recovered freeway factors within {worst:.3f} of the truth -> {'ok' if ok else 'FAILED'}")
    return 0 if ok else 1


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("polls", nargs="?", help="CSV written by collect_wsdot.py")
    parser.add_argument("--out")
    parser.add_argument("--assumed", default=str(ASSUMED))
    parser.add_argument("--selftest", action="store_true")
    args = parser.parse_args()
    if args.selftest:
        return selftest(args.out)
    args.out = args.out or "data_prep/traffic_measured.csv"
    if not args.polls:
        parser.error("give the polls CSV, or --selftest")
    polls = read_polls(args.polls)
    if not polls:
        print("no usable polls", file=sys.stderr)
        return 1
    profile, notes, routes = calibrate(polls, load_profile(args.assumed))
    first, last = min(p[0] for p in polls), max(p[0] for p in polls)
    write_profile(args.out, profile, notes, f"{len(polls)} polls of {routes} routes, {first:%Y-%m-%d} to {last:%Y-%m-%d}")
    print("\n".join(notes))
    print(f"wrote {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
