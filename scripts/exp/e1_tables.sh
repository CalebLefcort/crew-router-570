#!/usr/bin/env bash
# E1: building the drive-time tables, serial vs OpenMP, one table vs twelve
# hourly tables, static vs dynamic scheduling.
source "$(dirname "$0")/common.sh"
make_world jobs1000 1000
I=data/exp/jobs1000.csv
# Twelve tables take about a minute serially, so that part uses fewer repetitions
# and only the dynamic schedule (static vs dynamic is compared on one table).
if [ "$QUICK" = 1 ]; then REPS=1; WARM=0; TREPS=1; else REPS=5; WARM=1; TREPS=2; fi

echo "E1: one free-flow table"
build/bench_matrix "$G" "$I" --threads "$THREADS" --reps "$REPS" --warmup "$WARM" > "$OUT/e1_freeflow.csv"
echo "E1: twelve hourly tables"
build/bench_matrix "$G" "$I" --threads "$THREADS" --reps "$TREPS" --warmup 0 --schedules dynamic \
    --traffic "$TRAFFIC" > "$OUT/e1_traffic.csv"
