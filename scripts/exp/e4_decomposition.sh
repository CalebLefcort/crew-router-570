#!/usr/bin/env bash
# E4: the multi-week decomposition.
#   strong scaling: one 15-day plan, a fixed number of rounds, 1..16 workers
#                   (the plan comes out identical; only the wall time changes)
#   weak scaling:   2, 4, 8, 16 planning days with 70 jobs per day, one worker
#                   per two-day piece, a fixed number of rounds
#   versus islands: the whole-plan search given the 16-worker run's time, and
#                   the 1-worker run's time
source "$(dirname "$0")/common.sh"
make_world jobs1000 1000
if [ "$QUICK" = 1 ]; then ROUNDS=4; WORKERS="1 4 16"; DAYS="2 8"; else ROUNDS=40; WORKERS="1 2 4 8 15 16"; DAYS="2 4 8 16"; fi

rm -f "$OUT/e4_strong.csv" "$OUT/e4_weak.csv" "$OUT/e4_islands.csv"
for seed in $SEEDS; do
  for w in $WORKERS; do
    echo "E4 strong: seed $seed, $w workers, $ROUNDS rounds"
    build/solve data/exp/jobs1000.csv data/exp/jobs1000-traffic.mat --days 15 --decompose 1 --workers "$w" \
        --days-per-piece 2 --crews-per-piece 8 --rounds "$ROUNDS" --time 100000 --seed "$seed" \
        --stats "$OUT/e4_strong.csv" --tag strong > /dev/null
  done
  # The whole-plan search, given as long as 16 workers needed, then as long as 1 worker needed.
  for w in 16 1; do
    secs=$(awk -F, -v s="$seed" -v w="$w" '$1=="strong" && $5==w && $12==s {print $14}' "$OUT/e4_strong.csv")
    echo "E4 islands: seed $seed, ${secs} s (the $w-worker time)"
    build/solve data/exp/jobs1000.csv data/exp/jobs1000-traffic.mat --days 15 --islands 8 --threads 2 \
        --time "$secs" --seed "$seed" --stats "$OUT/e4_islands.csv" --tag "islands-t$w" > /dev/null
  done
done

for d in $DAYS; do
  make_world "days$d" $((70 * d))
  w=$((d / 2))
  for seed in $SEEDS; do
    echo "E4 weak: seed $seed, $d days, $((70 * d)) jobs, $w workers"
    build/solve "data/exp/days$d.csv" "data/exp/days$d-traffic.mat" --days "$d" --decompose 1 --workers "$w" \
        --days-per-piece 2 --rounds "$ROUNDS" --time 100000 --seed "$seed" --stats "$OUT/e4_weak.csv" \
        --tag weak > /dev/null
  done
done
