#!/usr/bin/env bash
# E3: where to spend 15 hardware threads on a one-day plan: from 15 searches of
# one thread each to one search with 15 threads. Plan quality after a fixed time.
# (15, not 16: using every virtual CPU makes fine-grained steps stall; see E2.)
source "$(dirname "$0")/common.sh"
make_world jobs1000 1000
if [ "$QUICK" = 1 ]; then SECS=10; else SECS=60; fi

rm -f "$OUT/e3.csv"
for seed in $SEEDS; do
  for split in "15 1" "5 3" "3 5" "1 15"; do
    set -- $split
    echo "E3: seed $seed, $1 searches x $2 threads, $SECS s"
    build/solve data/exp/jobs1000.csv data/exp/jobs1000-traffic.mat --time "$SECS" --islands "$1" --threads "$2" \
        --seed "$seed" --stats "$OUT/e3.csv" --tag "${1}x${2}" > /dev/null
  done
done
