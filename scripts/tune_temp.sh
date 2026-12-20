#!/usr/bin/env bash
# Compares simulated-annealing start temperatures on one instance.
# Usage: scripts/tune_temp.sh [seconds] [instance] [matrix]
set -euo pipefail
cd "$(dirname "$0")/.."

SECS=${1:-60}
I=${2:-data/jobs1000.csv}
M=${3:-data/jobs1000-traffic.mat}
mkdir -p results/bin
BIN=results/bin/solve-tune
cp build/solve "$BIN"  # a frozen copy, so rebuilding during the runs is safe

for T in 0 3 10 30; do
  echo "=== temp-start $T (temp-end = start / 100)"
  END=$(python3 -c "print($T / 100)")
  "$BIN" "$I" "$M" --time "$SECS" --islands 8 --threads 2 --temp-start "$T" --temp-end "$END" \
      --trace "results/tune-t$T.csv" | grep -E 'scheduled|crew time|search'
done
