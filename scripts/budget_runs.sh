#!/usr/bin/env bash
# How plan quality grows with the time budget, on one core versus the whole
# machine. Runs one at a time so they never compete for cores.
# Usage: scripts/budget_runs.sh [instance] [matrix] [budgets in seconds...]
set -euo pipefail
cd "$(dirname "$0")/.."

I=${1:-data/jobs1000.csv}
M=${2:-data/jobs1000-traffic.mat}
shift $(( $# > 2 ? 2 : $# ))
BUDGETS=${*:-120 300 600}
mkdir -p results/bin results/budget
BIN=results/bin/solve-budget
cp build/solve "$BIN"  # a frozen copy, so rebuilding during the runs is safe

for S in $BUDGETS; do
  echo "=== ${S} s on 1 core"
  "$BIN" "$I" "$M" --time "$S" --islands 1 --threads 1 --trace "results/budget/serial-${S}s.csv"
  echo "=== ${S} s on 8 islands x 2 threads"
  "$BIN" "$I" "$M" --time "$S" --islands 8 --threads 2 --trace "results/budget/parallel-${S}s.csv"
done
echo "=== done"
