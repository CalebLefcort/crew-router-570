#!/usr/bin/env bash
# E8: what traffic and the waiting-job priority do to the plan (proposal,
# evaluation plan, last item).
#   part A: plan a 1,000-job day with free-flow tables, then re-drive it with
#           the hourly traffic tables (--replay); compare with planning in traffic
#   part B: sweep --lambda (priority per day waited) and record drive time,
#           working time and how long the scheduled jobs had waited
source "$(dirname "$0")/common.sh"
make_world jobs1000 1000
I=data/exp/jobs1000.csv
if [ "$QUICK" = 1 ]; then SECS=5; LAMBDAS="0 2 8"; else SECS=30; LAMBDAS="0 0.5 1 2 4 8"; fi

echo "seed,planned_with,late_crews,worst_late_min,drive_planned_h,drive_actual_h,working_pct,scheduled" > "$OUT/e8_traffic.csv"
for seed in $SEEDS; do
  echo "E8 traffic: seed $seed"
  out=$(build/solve "$I" data/exp/jobs1000.mat --time "$SECS" --islands 5 --threads 3 --seed "$seed" \
        --replay data/exp/jobs1000-traffic.mat)
  late=$(sed -n 's/.*replayed with the --replay tables: \([0-9]*\) of .*/\1/p' <<< "$out")
  worst=$(sed -n 's/.*worst by \([0-9.]*\) min.*/\1/p' <<< "$out"); worst=${worst:-0}
  dact=$(sed -n 's/.*driving \([0-9.]*\) h instead of the planned \([0-9.]*\) h.*/\1/p' <<< "$out")
  dpl=$(sed -n 's/.*driving \([0-9.]*\) h instead of the planned \([0-9.]*\) h.*/\2/p' <<< "$out")
  work=$(sed -n 's/^crew time: working \([0-9.]*\)%.*/\1/p' <<< "$out")
  sch=$(sed -n 's/^scheduled \([0-9]*\) of .*/\1/p' <<< "$out")
  echo "$seed,free-flow,$late,$worst,$dpl,${dact:-$dpl},$work,$sch" >> "$OUT/e8_traffic.csv"
  out=$(build/solve "$I" data/exp/jobs1000-traffic.mat --time "$SECS" --islands 5 --threads 3 --seed "$seed")
  d=$(sed -n 's/^crew time: .*billed, \([0-9.]*\) h driving.*/\1/p' <<< "$out")
  work=$(sed -n 's/^crew time: working \([0-9.]*\)%.*/\1/p' <<< "$out")
  sch=$(sed -n 's/^scheduled \([0-9]*\) of .*/\1/p' <<< "$out")
  echo "$seed,traffic,0,0,$d,$d,$work,$sch" >> "$OUT/e8_traffic.csv"
done

echo "seed,lambda,working_pct,driving_pct,idle_pct,drive_h,billed_h,wait_done_avg,wait_left_avg,scheduled" > "$OUT/e8_lambda.csv"
for seed in $SEEDS; do
  for lam in $LAMBDAS; do
    echo "E8 lambda: seed $seed, lambda $lam"
    out=$(build/solve "$I" data/exp/jobs1000-traffic.mat --time "$SECS" --islands 5 --threads 3 --seed "$seed" --lambda "$lam")
    ct=$(sed -n 's/^crew time: working \([0-9.]*\)%, driving \([0-9.]*\)%, idle \([0-9.]*\)%  (\([0-9.]*\) h billed, \([0-9.]*\) h driving).*/\1,\2,\3,\5,\4/p' <<< "$out")
    w=$(sed -n 's/^days waited when done: avg \([0-9.]*\); jobs left out have waited avg \([0-9.]*\).*/\1,\2/p' <<< "$out")
    sch=$(sed -n 's/^scheduled \([0-9]*\) of .*/\1/p' <<< "$out")
    echo "$seed,$lam,$ct,$w,$sch" >> "$OUT/e8_lambda.csv"
  done
done
