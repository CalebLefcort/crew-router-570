#!/usr/bin/env bash
# Local repair on the 15-day plan for the 1,000-job instance: one
# run per kind of event, each against the same saved plan. The first one also
# re-plans everything for 10 s to compare the cost and how many jobs move.
set -e
cd "$(dirname "$0")/.."
INST=data/jobs1000.csv MAT=data/jobs1000-traffic.mat PLAN=results/plan-15day.txt
if [ ! -f $PLAN ]; then
    build/solve $INST $MAT --days 15 --time 30 --decompose 1 --workers 15 --days-per-piece 2         --crews-per-piece 8 --out results/plan-15day.csv --save-plan $PLAN | tail -2
fi
run() { echo; echo "=== $*"; build/reschedule $INST $MAT $PLAN "$@" --days 15 --show 12; }
run cancel 402 --compare-full 10 --workers 15
run move 710 2
run crew-out 3 2 --compare-full 10 --workers 15
run overrun 306 11:00 60
