#!/usr/bin/env bash
# E6 (CUDA stretch goal): one scoring step on the CPU (1 and 15 threads)
# versus the hybrid step (GPU for insert/exchange moves, 1 or 15 CPU threads
# for the rest), as the number of jobs grows, with and without traffic.
# One process per configuration, round-robin, like E2.
source "$(dirname "$0")/common.sh"
if [ "$QUICK" = 1 ]; then SIZES="1000"; ROUNDS=2; else SIZES="250 1000 2000 4000"; ROUNDS=3; fi
mkdir -p data/exp/plans
echo "jobs,crews,days,tables,scheduled,waiting,table_mb,threads,reps,seconds_per_step,gpu" > "$OUT/e6.csv"
for n in $SIZES; do
  make_world "jobs$n" "$n"
  for m in "" "-traffic"; do
    echo "E6: $n jobs${m:+, traffic}"
    plan=data/exp/plans/jobs$n$m-c15.txt
    for round in $(seq "$ROUNDS"); do
      for cfg in "1 0" "15 0" "1 1" "15 1"; do
        set -- $cfg
        build/bench_scoring "data/exp/jobs$n.csv" "data/exp/jobs$n$m.mat" --crews 15 --threads "$1" --gpu "$2" \
            --reps 20 --plan "$plan" --header 0 >> "$OUT/e6.csv"
      done
    done
  done
done
