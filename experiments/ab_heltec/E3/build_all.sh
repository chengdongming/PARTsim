#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
python prepare_native.py
mkdir -p result results
cd native
make -j"${JOBS:-4}"
for script in build_aff build_rebind build build_bound build_cpu; do
  bash "../$script.sh"
done
