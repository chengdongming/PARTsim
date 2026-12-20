#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
if [[ -e native/random3 || -f result/host.csv || -f results/triple.csv ]]; then
  echo "Use a fresh copy for a new simulation. Existing results will not be overwritten." >&2
  exit 1
fi
bash build_all.sh
cd native
for script in campaign rebind check3 analyze run run_bound run_cpu summary; do
  python "../$script.py"
done
