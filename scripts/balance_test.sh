#!/usr/bin/env bash
# Load balancing for the decomposition: how busy the workers are, and how good
# the plan gets, with each balancing step turned on in turn.
# Usage: scripts/balance_test.sh [seconds] [workers]
set -euo pipefail
cd "$(dirname "$0")/.."

SECS=${1:-30}
W=${2:-16}
I=data/jobs1000.csv
M=data/jobs1000-traffic.mat
mkdir -p results/balance
run() {
  local name=$1; shift
  echo "=== $name"
  build/solve "$I" "$M" --days 15 --time "$SECS" --decompose 1 --workers "$W" --days-per-piece 2 \
      --trace "results/balance/$name.csv" "$@" | grep -E 'crew time|rounds|busy'
}
run fixed-16pieces      --crews-per-piece 8 --largest-first 0 --balance 0
run lpt-16pieces        --crews-per-piece 8 --largest-first 1 --balance 0
run balanced-16pieces   --crews-per-piece 8 --largest-first 1 --balance 1
run balanced-32pieces   --crews-per-piece 4 --largest-first 1 --balance 1
