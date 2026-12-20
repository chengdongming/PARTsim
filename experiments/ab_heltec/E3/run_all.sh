#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
if [[ $# -gt 1 || ( $# -eq 1 && $1 != --build-only ) ]]; then
  echo "Usage: bash E3/run_all.sh [--build-only]" >&2
  exit 2
fi
if [[ $# -eq 0 ]] && [[ -e native/random3 || -f result/host.csv || -f results/triple.csv ]]; then
  echo "Use a fresh copy for a new simulation. Existing results will not be overwritten." >&2
  exit 1
fi
python prepare_native.py
mkdir -p result results
cd native
make -j"${JOBS:-4}"
if [[ $# -eq 1 ]]; then exit 0; fi
for script in campaign check3 decisions summary; do
  python "../$script.py"
done
