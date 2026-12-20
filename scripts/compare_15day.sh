#!/usr/bin/env bash
# One 15-workday plan three ways, same time budget: one search over the whole
# plan (islands), decomposition on 1 worker, decomposition on all workers.
# Usage: scripts/compare_15day.sh [seconds] [workers]
set -euo pipefail
cd "$(dirname "$0")/.."

SECS=${1:-60}
W=${2:-16}
I=data/jobs1000.csv
M=data/jobs1000-traffic.mat
mkdir -p results/compare

echo "=== A: whole-plan search, 8 islands x 2 threads"
build/solve "$I" "$M" --days 15 --time "$SECS" --islands 8 --threads 2 --trace results/compare/islands.csv
echo
echo "=== B: decomposition, 1 worker"
build/solve "$I" "$M" --days 15 --time "$SECS" --decompose 1 --workers 1 --days-per-piece 2 --crews-per-piece 8 \
    --trace results/compare/decomp-1.csv
echo
echo "=== C: decomposition, $W workers"
build/solve "$I" "$M" --days 15 --time "$SECS" --decompose 1 --workers "$W" --days-per-piece 2 --crews-per-piece 8 \
    --trace "results/compare/decomp-$W.csv" --out results/plan-15day-decomp.csv
