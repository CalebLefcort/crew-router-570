#!/usr/bin/env bash
# One-time setup: Python environment for map data, then the C++ build and tests.
set -euo pipefail
cd "$(dirname "$0")/.."

# python3 -m venv needs the python3-venv apt package (sudo); virtualenv does not.
if ! python3 -m venv .venv 2>/dev/null; then
  rm -rf .venv
  python3 -m pip install --user --quiet virtualenv
  python3 -m virtualenv -q .venv
fi
.venv/bin/pip install --quiet --upgrade pip
.venv/bin/pip install --quiet -r data_prep/requirements.txt

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
