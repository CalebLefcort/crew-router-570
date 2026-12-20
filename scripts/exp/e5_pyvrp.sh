#!/usr/bin/env bash
# E5: solution quality against PyVRP (hybrid genetic search), one day, no
# traffic. PyVRP runs on one core; ours runs on one thread and on 15 threads
# (5 searches x 3 threads), with the same time limit. All plans are scored
# by evaluate_plan with the same rules.
source "$(dirname "$0")/common.sh"
if [ "$QUICK" = 1 ]; then SIZES="250"; TIMES="10"; else SIZES="250 1000"; TIMES="10 60"; fi
SIZES=${E5_SIZES:-$SIZES}   # E5_SIZES=1000 E5_KEEP=1: add sizes to an existing e5.csv
mkdir -p data/exp/plans
[ "${E5_KEEP:-0}" = 1 ] || rm -f "$OUT/e5.csv" "$OUT/e5_pyvrp_infeasible.txt"
for n in $SIZES; do
  make_world "jobs$n" "$n"
  I=data/exp/jobs$n.csv
  M=data/exp/jobs$n.mat
  for secs in $TIMES; do
    for seed in $SEEDS; do
      echo "E5: $n jobs, $secs s, seed $seed"
      plan=data/exp/plans/pyvrp-$n-$secs-$seed.txt
      # PyVRP exits 1 when it has no feasible plan in time (it happens at 1,000
      # jobs with short limits); record that instead of a score.
      if .venv/bin/python baselines/pyvrp_solve.py "$I" "$M" --time "$secs" --seed "$seed" --out "$plan"; then
        build/evaluate_plan "$I" "$M" "$plan" --stats "$OUT/e5.csv" --tag pyvrp --seed "$seed" --seconds "$secs"
      else
        echo "$n,$secs,$seed" >> "$OUT/e5_pyvrp_infeasible.txt"
      fi
      build/solve "$I" "$M" --time "$secs" --islands 1 --threads 1 --seed "$seed" --stats "$OUT/e5.csv" \
          --tag ours-1thread > /dev/null
      build/solve "$I" "$M" --time "$secs" --islands 5 --threads 3 --seed "$seed" --stats "$OUT/e5.csv" \
          --tag ours-15threads > /dev/null
    done
  done
done
