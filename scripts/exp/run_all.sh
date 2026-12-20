#!/usr/bin/env bash
# Runs E1-E6 and E8 one after another (never in parallel, so they don't compete for
# cores), then draws the figures. QUICK=1 for a few-minute check run.
set -euo pipefail
cd "$(dirname "$0")"
for e in e1_tables e2_scoring e3_allocation e4_decomposition e5_pyvrp e6_gpu e8_traffic_priority; do
  if [ "$e" = e6_gpu ] && ! command -v nvcc > /dev/null; then echo "=== $e skipped (no CUDA)"; continue; fi
  echo "=== $e"
  ./$e.sh
done
cd ../..
.venv/bin/python analysis/plots.py
echo "=== done"
