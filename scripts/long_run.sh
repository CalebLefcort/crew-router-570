#!/usr/bin/env bash
# The nightly-window question: how good is the plan after a long run on one
# core versus the whole machine? Runs serial, then parallel, one after the
# other so they never compete for cores.
# Usage: scripts/long_run.sh [seconds] [instance] [matrix]
set -euo pipefail
cd "$(dirname "$0")/.."

SECS=${1:-1800}
I=${2:-data/jobs1000.csv}
M=${3:-data/jobs1000-traffic.mat}
mkdir -p results/bin
BIN=results/bin/solve-long
cp build/solve "$BIN"  # a frozen copy, so rebuilding during the runs is safe

echo "=== 1 core, $SECS s"
"$BIN" "$I" "$M" --time "$SECS" --islands 1 --threads 1 --trace "results/long-serial.csv"
echo "=== 8 islands x 2 threads, $SECS s"
"$BIN" "$I" "$M" --time "$SECS" --islands 8 --threads 2 --trace "results/long-isl8x2.csv" \
    --out results/plan1000-long.csv
