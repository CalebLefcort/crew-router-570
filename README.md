# crew-router

A parallel scheduler that plans field crews a few weeks ahead: which jobs from
a backlog each crew does on each day, and in what order. The goal is to keep
crews working (every minute driving or idle is waste) while serving jobs that
have waited longest first, with time-of-day traffic and dates promised to
customers. Built for TCSS 570 (Parallel Computing) with C++17, OpenMP and
Pthreads.

All locations are synthetic points on the Seattle-area road network from
OpenStreetMap. No real company data is used.

## Report

The project report (ACM format) is in `report/` (`main.tex`; build with
`tectonic main.tex`). Its figures come from `scripts/exp/run_all.sh`.

## Status

| Part | State |
| --- | --- |
| Road network download (`data_prep/fetch_graph.py`) | done |
| Instance generator (`make_instance`) | done |
| Drive-time tables, serial and OpenMP, one per hour with traffic (`build_matrix`) | done, traffic factors **assumed** |
| One-day and multi-week solver: iterated local search, OpenMP move scoring, Pthreads islands (`solve`) | done |
| Multi-week decomposition: pieces solved by worker Pthreads, barrier, shifting boundaries (`solve --decompose 1`) | done |
| Experiments E1-E6 and E8 and figures (`scripts/exp`, `analysis/plots.py`, `analysis/plots_extra.py`) | done |
| PyVRP comparison, scored with our rules (`baselines/pyvrp_solve.py`, `evaluate_plan`) | done |
| WSDOT travel-time collector (`data_prep/collect_wsdot.py`) | written; needs an access code |
| Traffic calibration from collected WSDOT data (`data_prep/calibrate_traffic.py`) | done (self-tested); waiting for data |
| CUDA move scoring: GPU scores insert/exchange moves while OpenMP scores the rest (`--gpu 1`) | done (built when nvcc is found) |
| Optional constraints, off by default: appointment windows, crew skills, two-person jobs, several yards, a lunch break, per-crew hours | done |
| Local repair after a cancellation, date change, crew out, job running long, or new sale (`reschedule`) | done |

## Setup (WSL Ubuntu)

```bash
./scripts/setup.sh        # Python venv, C++ build, tests
```

## Usage

```bash
# Road network -> data/seattle-metro.graph (one-time download)
.venv/bin/python data_prep/fetch_graph.py --area seattle-metro

# A yard plus 1,000 jobs with random durations and days waiting
build/make_instance data/seattle-metro.graph --jobs 1000 --crews 15 --seed 1 --out data/jobs1000.csv

# Drive-time tables: one free-flow table, or one per hour with traffic
build/build_matrix data/seattle-metro.graph data/jobs1000.csv --out data/jobs1000.mat
build/build_matrix data/seattle-metro.graph data/jobs1000.csv --traffic data_prep/traffic_assumed.csv \
    --out data/jobs1000-traffic.mat
.venv/bin/python data_prep/validate_matrix.py data/seattle-metro.graph data/jobs1000.csv \
    data/jobs1000-traffic.mat --traffic data_prep/traffic_assumed.csv   # cross-check against SciPy

# Plan one day (8 searches sharing their best plan, 2 OpenMP threads each)
build/solve data/jobs1000.csv data/jobs1000-traffic.mat --time 10 --islands 8 --threads 2 --out results/plan.csv

# Plan 15 workdays with the decomposition (16 worker threads)
build/solve data/jobs1000.csv data/jobs1000-traffic.mat --days 15 --time 60 --decompose 1 --workers 16 \
    --days-per-piece 2 --crews-per-piece 8 --out results/plan-15day.csv --save-plan results/plan-15day.txt

# Interactive map of a plan: routes along the roads, drawn on the project's own road network
.venv/bin/python analysis/route_map.py results/plan-15day.csv --graph data/seattle-metro.graph \
    --instance data/jobs1000.csv --out results/maps/plan-15day.html

# Repair a saved 15-day plan after one event, touching only the crew-days involved
build/reschedule data/jobs1000.csv data/jobs1000-traffic.mat results/plan-15day.txt cancel 402 --days 15
build/reschedule ... move JOB DAY | crew-out CREW DAY | overrun JOB 11:00 60 | new JOB  [--compare-full 10]
scripts/demo_reschedule.sh      # one of each, with full re-plans for comparison

# Experiments E1-E6, E8 and figures (QUICK=1 for a few-minute check run; about 90 minutes in full)
scripts/exp/run_all.sh          # results/exp/*.csv, results/plots/*.png, results/plots/summary.txt

# Traffic: record WSDOT freeway travel times for a few weeks, then calibrate
WSDOT_ACCESS_CODE=... .venv/bin/python data_prep/collect_wsdot.py --every 5
.venv/bin/python data_prep/calibrate_traffic.py data/wsdot/travel_times.csv --out data_prep/traffic_measured.csv
```

Useful `solve` options: `--replay OTHER.mat` re-drives the finished plan with
other tables (plan without traffic, drive in traffic); `--stats runs.csv`
appends one CSV row per run; `--trace trace.csv` records every improvement.

## Design notes

- Objective: keep crews working. Jobs are priced the same per minute, so a
  job left out of the plan costs its length plus `--lambda` work-minutes for
  every day it has waited and will wait. Doing a job d days from now costs
  lambda x d. Moving a job off its promised day costs `--promised-penalty`
  (default 60). Jobs may wait at most `--must-do-days` (30) in total. Driving
  costs `--drive-weight` (0.1) per minute on top, for fuel and wear.
- Drive times start as free-flow seconds from speed limits (or typical speeds
  for the road type). With `--traffic`, each road class is slowed by an
  hourly factor and one table is built per hour. A trip's time is
  interpolated between hourly midpoints, and tables are adjusted so leaving
  later never means arriving earlier.
- `data_prep/traffic_assumed.csv` holds **placeholder** factors, not
  measurements. `data_prep/collect_wsdot.py` records WSDOT's live freeway
  travel times so they can be replaced with calibrated values.
- Each drive-time table row comes from one Dijkstra search, which stops once
  every point is reached and resets only the nodes it touched. Searches are
  independent, so OpenMP runs them in parallel with no shared writes, and the
  result is bit-for-bit identical to the serial one.
- The solver scores every possible move each step and applies the best one.
  Ties are broken by a fixed order, so 1 or 16 OpenMP threads follow the exact
  same search path; extra threads only make each step faster.
- The decomposition splits a multi-week plan into pieces (two days each by
  default, optionally also by crew group). Worker threads take pieces off an
  atomic counter, biggest first, each with an iteration budget scaled so
  pieces take about equally long. Pieces share nothing; a `pthread_barrier`
  ends each round, the main thread merges, and the next round shifts the
  boundaries so jobs can cross between neighboring days. Each piece has its
  own seeded random stream, so a run with a fixed number of rounds gives the
  same plan for any number of workers.
- GPU scoring (`src/gpu_kernels.cu`, `src/gpu_scoring.cpp`): one CUDA thread
  per (waiting job, route) scores every insertion and exchange, and each block
  reduces to its best move in shared memory. The drive-time tables go to the
  GPU once; each step uploads only the routes. Meanwhile OpenMP threads score
  the other move types on the CPU. Both sides use the same double-precision
  formulas with fused multiply-add off (`-fmad=false`, `-ffp-contract=off`), so
  they pick identical moves. The kernel file avoids the C++ standard library
  because nvcc 11.5 cannot parse GCC 11's `<functional>`.
- Local repair (`src/reschedule.cpp`): an event first changes the plan
  directly (a job comes out, a crew-day is emptied and locked, every crew's
  day 1 is cut at the current time so started stops leave the plan and the
  rest starts from where each crew is). The displaced jobs are then placed
  on the crew-days that could take them (inserts, and exchanges that bump a
  job whose lateness costs less), and only the crew-days that changed are
  re-optimized together. After a cancellation the freed time is filled from
  the backlog or by pulling jobs forward from later days. A job that no
  longer fits goes to its cheapest place anywhere; if that would break its
  pinned day or must-do deadline, room is made on an earlier day by bumping
  jobs that can wait. Each repair reports every job whose day, crew or
  arrival time (by more than 30 minutes) changed.
- Point 0 of every instance is the main yard; points 1..n are jobs, and any
  extra yards and crew homes follow the jobs.
