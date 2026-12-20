"""Experiment E5 baseline: solve a one-day crew-router instance with PyVRP
(hybrid genetic search) and write its routes as a crew-router plan file, so
evaluate_plan can score them with exactly the same rules as our solver.

    .venv/bin/python baselines/pyvrp_solve.py INSTANCE MATRIX --time 60 --seed 1 --out plan.txt

The mapping keeps both objectives identical up to a constant factor 1/w,
where w is the drive weight:
  - drive times (seconds) are PyVRP distances and durations; distance cost 1
  - each job is optional, with a prize equal to the cost our objective charges
    for leaving it out, divided by w; must-do jobs (waited too long) are
    required instead of carrying our huge must-do penalty as a prize
  - every crew has the 8-to-5 shift as its maximum route duration
Prizes are large next to drive costs (a minute of work is worth 10 minutes of
driving), so PyVRP's adaptive penalty for running past the end of a route
starts out too cheap and its search drifts into overtime. Its penalties are
therefore updated more often and grow faster than the defaults
(solutions_between_updates 10 instead of 50, penalty_increase 2.0 instead of
1.34).
PyVRP needs integers, so drive times are rounded to whole seconds; the final
plan is re-scored on the exact tables by evaluate_plan. One day, no traffic:
PyVRP has no time-of-day travel times.
"""

import argparse
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "data_prep"))

from crew_io import load_instance, load_matrix  # noqa: E402
from pyvrp import Model, PenaltyParams, SolveParams  # noqa: E402
from pyvrp.stop import MaxRuntime  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("instance")
    parser.add_argument("matrix")
    parser.add_argument("--time", type=float, default=60.0)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--crews", type=int)
    parser.add_argument("--lambda", dest="lam", type=float, default=2.0)
    parser.add_argument("--drive-weight", type=float, default=0.1)
    parser.add_argument("--must-do-days", type=int, default=30)
    parser.add_argument("--out", required=True)
    args = parser.parse_args()

    header, points = load_instance(args.instance)
    tables, _, _ = load_matrix(args.matrix)
    if tables.shape[0] != 1:
        print("PyVRP has no time-of-day travel times; pass a free-flow (single table) matrix", file=sys.stderr)
        return 2
    drive = tables[0]
    crews = args.crews or header.get("crews", 15)
    shift_s = (header.get("shift_end_min", 1020) - header.get("shift_start_min", 480)) * 60
    w = args.drive_weight

    t0 = time.time()
    m = Model()
    locations = [m.add_depot(x=0, y=0, tw_early=0, tw_late=shift_s)]
    for pt in points[1:]:
        # Our cost of leaving the job out of a one-day plan (Problem::job_cost(p, -1)).
        penalty = (pt["duration_min"] + args.lam * (pt["days_waiting"] + 1)) * 60.0
        must_do = pt["days_waiting"] >= args.must_do_days
        locations.append(m.add_client(x=0, y=0, service_duration=pt["duration_min"] * 60, tw_early=0,
                                      tw_late=shift_s, prize=0 if must_do else int(round(penalty / w)),
                                      required=must_do))
    m.add_vehicle_type(num_available=crews, max_duration=shift_s, tw_early=0, tw_late=shift_s,
                       unit_distance_cost=1)
    n = len(locations)
    seconds = drive.round().astype("int64")
    for i in range(n):
        row = seconds[i]
        for j in range(n):
            if i != j:
                m.add_edge(locations[i], locations[j], distance=int(row[j]), duration=int(row[j]))
    build_s = time.time() - t0

    params = SolveParams(penalty=PenaltyParams(solutions_between_updates=10, penalty_increase=2.0))
    result = m.solve(stop=MaxRuntime(args.time), seed=args.seed, display=False, params=params)
    best = result.best
    routes = [list(r.visits()) for r in best.routes()]
    with open(args.out, "w") as f:
        for k in range(crews):
            f.write(" ".join(str(x) for x in routes[k]) + "\n" if k < len(routes) else "\n")
    print(f"PyVRP: {'feasible' if best.is_feasible() else 'INFEASIBLE'}, {sum(map(len, routes))} jobs on "
          f"{len(routes)} routes, model built in {build_s:.1f} s, searched {result.runtime:.1f} s, "
          f"{result.num_iterations} iterations; wrote {args.out}")
    return 0 if best.is_feasible() else 1


if __name__ == "__main__":
    sys.exit(main())
