#!/usr/bin/env bash
# End-to-end benchmark: starts matchbook_server, drives it with loadgen at
# several rates, and prints throughput and latency for each.
#
#   scripts/e2e_bench.sh [threaded|single] [seconds per rate]
#
# Output is also saved to bench/results/.
set -euo pipefail

cd "$(dirname "$0")/.."
mode="${1:-threaded}"
secs="${2:-5}"
port=9310

cmake --preset release >/dev/null
cmake --build --preset release -j >/dev/null

server_flags=(--port "$port")
if [[ "$mode" == "single" ]]; then
  server_flags+=(--single-thread)
fi

host_tag="$(uname -s | tr '[:upper:]' '[:lower:]')-$(uname -m)"
out="bench/results/$(date +%Y%m%d-%H%M%S)-e2e-${mode}-${host_tag}.txt"

./build/release/src/app/matchbook_server "${server_flags[@]}" >/tmp/matchbook_server.log 2>&1 &
server_pid=$!
trap 'kill $server_pid 2>/dev/null || true' EXIT
sleep 0.5

{
  echo "# matchbook end-to-end benchmark ($mode server)"
  echo "# $(date -u +%Y-%m-%dT%H:%M:%SZ)  $(uname -srm)"
  if [[ "$(uname -s)" == "Darwin" ]]; then
    echo "# CPU: $(sysctl -n machdep.cpu.brand_string)"
  else
    echo "# CPU: $(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2 | sed 's/^ //'), $(nproc) logical CPUs"
  fi
  for rate in 10000 100000 500000; do
    echo
    ./build/release/tools/loadgen --port "$port" --rate "$rate" --duration "$secs" --connections 4
  done
  echo
  echo "# max throughput: unlimited rate, at most 256 requests in flight per connection"
  ./build/release/tools/loadgen --port "$port" --rate 0 --duration "$secs" --connections 4 --window 256
} | tee "$out"

kill -INT $server_pid
wait $server_pid || true
trap - EXIT
echo
tail -3 /tmp/matchbook_server.log | tee -a "$out"
echo "Saved $out"
