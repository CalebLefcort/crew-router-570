# Shared settings for the experiment scripts. QUICK=1 runs a small version of
# each experiment (minutes) to check the pipeline; the default is the full run.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."

G=data/seattle-metro.graph
TRAFFIC=data_prep/traffic_assumed.csv
OUT=results/exp
mkdir -p "$OUT" data/exp
QUICK=${QUICK:-0}

# Move scoring runs thousands of short parallel steps back to back. With the
# default (passive) policy idle OpenMP threads go to sleep between steps and
# waking them dominates; spinning keeps the team ready. Measured on this
# laptop: 16 threads 0.67 ms per step passive vs 0.29 ms active (1,000 jobs, traffic).
export OMP_WAIT_POLICY=active

if [ "$QUICK" = 1 ]; then
  THREADS=1,4,16
  SEEDS="1"
else
  THREADS=1,2,4,8,16
  SEEDS="1 2 3 4 5"
fi

# make_world NAME JOBS: instance plus free-flow and traffic tables, built once.
make_world() {
  local name=$1 jobs=$2
  local inst=data/exp/$name.csv
  [ -f "$inst" ] || build/make_instance "$G" --jobs "$jobs" --crews 15 --seed 1 --out "$inst" > /dev/null
  [ -f "data/exp/$name.mat" ] || build/build_matrix "$G" "$inst" --out "data/exp/$name.mat" > /dev/null
  [ -f "data/exp/$name-traffic.mat" ] ||
    build/build_matrix "$G" "$inst" --traffic "$TRAFFIC" --out "data/exp/$name-traffic.mat" > /dev/null
}
