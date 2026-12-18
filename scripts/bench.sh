#!/usr/bin/env bash
# Builds a Release build and runs the order book microbenchmarks.
#
#   scripts/bench.sh [extra Google Benchmark flags]
#
# Prints results to the terminal and saves JSON (with machine and compiler
# details) to bench/results/. Example: scripts/bench.sh --benchmark_filter=Cancel
set -euo pipefail

cd "$(dirname "$0")/.."
cmake --preset release >/dev/null
cmake --build --preset release -j >/dev/null

os="$(uname -s)"
if [[ "$os" == "Darwin" ]]; then
  cpu="$(sysctl -n machdep.cpu.brand_string)"
else
  cpu="$(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2 | sed 's/^ //')"
fi
host_tag="$(uname -s | tr '[:upper:]' '[:lower:]')-$(uname -m)"
out="bench/results/$(date +%Y%m%d-%H%M%S)-${host_tag}.json"

echo "CPU: ${cpu}"
echo "OS:  $(uname -srm)"
./build/release/bench/matchbook_bench \
  --benchmark_repetitions=5 \
  --benchmark_report_aggregates_only=true \
  --benchmark_context=cpu_model="${cpu}" \
  --benchmark_context=os="$(uname -srm)" \
  --benchmark_out="${out}" \
  --benchmark_out_format=json \
  "$@"
echo "Saved ${out}"
