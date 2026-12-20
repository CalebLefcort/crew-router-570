#!/usr/bin/env bash
# Plans a 1,000-job day with and without traffic and shows what ignoring
# traffic costs. Needs data/seattle-metro.graph (data_prep/fetch_graph.py).
set -euo pipefail
cd "$(dirname "$0")/.."

G=data/seattle-metro.graph
JOBS=${JOBS:-1000}
SECS=${SECS:-10}
I=data/jobs$JOBS.csv
mkdir -p results

build/make_instance "$G" --jobs "$JOBS" --crews 15 --seed 1 --out "$I"
build/build_matrix "$G" "$I" --out "data/jobs$JOBS.mat" | head -1
build/build_matrix "$G" "$I" --traffic data_prep/traffic_assumed.csv --out "data/jobs$JOBS-traffic.mat"

echo; echo "=== A: plan ignoring traffic, then drive it in traffic"
build/solve "$I" "data/jobs$JOBS.mat" --time "$SECS" --threads 8 --replay "data/jobs$JOBS-traffic.mat"

echo; echo "=== B: plan with traffic (8 OpenMP threads)"
build/solve "$I" "data/jobs$JOBS-traffic.mat" --time "$SECS" --threads 8 --out "results/plan$JOBS-traffic.csv"

echo; echo "=== C: plan with traffic (1 thread)"
build/solve "$I" "data/jobs$JOBS-traffic.mat" --time "$SECS" --threads 1

echo; echo "=== D: plan with traffic (8 Pthreads islands sharing their best plan)"
build/solve "$I" "data/jobs$JOBS-traffic.mat" --time "$SECS" --islands 8
