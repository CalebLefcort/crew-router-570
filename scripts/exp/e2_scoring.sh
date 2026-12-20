#!/usr/bin/env bash
# E2: one move-scoring step on 1..16 threads, as the number of jobs grows, as
# the number of crews grows, and with and without traffic. The table size
# column shows when the drive-time tables outgrow the 16 MB L3 cache.
#
# Each thread count runs in its own process (as the solver would), and the
# processes go round-robin over the thread counts several times, so drift in
# the laptop's clock speed hits every thread count alike. All processes for one
# configuration score the identical saved mid-search plan.
#
# Part 2 (e2_edge.csv): at 16 threads (every virtual CPU) an occasional run is
# many times slower, because a spinning thread that the host pauses holds up
# every step; 15 threads leaves one CPU free. Many separate runs at 8-16
# threads show where that starts.
source "$(dirname "$0")/common.sh"
if [ "$QUICK" = 1 ]; then
  SIZES="250 1000"; CREWS="5 15"; ROUNDS=2; THREADS=1,4,15,16; EDGE_ROUNDS=2
else
  SIZES="250 500 1000 2000 4000"; CREWS="5 15 45"; ROUNDS=3; THREADS=1,2,4,8,15,16; EDGE_ROUNDS=10
fi
mkdir -p data/exp/plans
rm -f "$OUT/e2.csv"
echo "jobs,crews,days,tables,scheduled,waiting,table_mb,threads,reps,seconds_per_step,gpu" > "$OUT/e2.csv"

configs=()
for n in $SIZES; do configs+=("$n 15"); done
for c in $CREWS; do [ "$c" = 15 ] || configs+=("1000 $c"); done

for cfg in "${configs[@]}"; do
  set -- $cfg
  n=$1; c=$2
  make_world "jobs$n" "$n"
  for m in "" "-traffic"; do
    echo "E2: $n jobs, $c crews${m:+, traffic}"
    plan=data/exp/plans/jobs$n$m-c$c.txt
    for round in $(seq "$ROUNDS"); do
      for t in ${THREADS//,/ }; do
        build/bench_scoring "data/exp/jobs$n.csv" "data/exp/jobs$n$m.mat" --crews "$c" --threads "$t" \
            --reps 20 --plan "$plan" --header 0 >> "$OUT/e2.csv"
      done
    done
  done
done

echo "E2 part 2: 8-16 threads, $EDGE_ROUNDS separate runs each"
echo "jobs,crews,days,tables,scheduled,waiting,table_mb,threads,reps,seconds_per_step,gpu" > "$OUT/e2_edge.csv"
for round in $(seq "$EDGE_ROUNDS"); do
  for t in 8 12 14 15 16; do
    build/bench_scoring data/exp/jobs1000.csv data/exp/jobs1000-traffic.mat --crews 15 --threads "$t" \
        --reps 20 --plan data/exp/plans/jobs1000-traffic-c15.txt --header 0 >> "$OUT/e2_edge.csv"
  done
done
