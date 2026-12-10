#!/usr/bin/env bash
# Run on a Linux Docker host, with the VTune environment loaded for profiling.
set -euo pipefail
cd "$(dirname "$0")"
mode=${1:-bad}
analysis=${2:-baseline}
case "$mode" in bad|good) ;; *) echo 'Mode must be bad|good' >&2; exit 2;; esac
case "$analysis" in baseline|hotspots|threading|hotspots-hw) ;; *) echo 'Invalid analysis' >&2; exit 2;; esac
image=${IMAGE:-profiling-trading-latency}
port=${PORT:-19090}
seconds=${SECONDS_TO_RUN:-15}
rate=${RATE:-1000}
warmup=${WARMUP:-2}
duration=${PROFILE_DURATION:-$((seconds+warmup+15))}
name="training-trade-$$"
output="$PWD/results/${mode}_${analysis}_$(date +%Y%m%d_%H%M%S)_$$"
mkdir -p "$output"
if [[ "$analysis" != baseline ]]; then
  command -v vtune >/dev/null || { echo 'Load the VTune environment first.' >&2; exit 1; }
fi
command -v docker >/dev/null
docker image inspect "$image" >/dev/null
options=(--network host)
# Narrow capability for user-mode profiler in this disposable lab only.
if [[ "$analysis" == threading || "$analysis" == hotspots ]]; then options+=(--cap-add=SYS_PTRACE); fi
if [[ -n "${CPUSET:-}" ]]; then options+=(--cpuset-cpus "$CPUSET"); fi
client=(python3 client.py)
if [[ -n "${CLIENT_CPU:-}" ]]; then client=(taskset -c "$CLIENT_CPU" "${client[@]}"); fi
cid=$(docker run --rm -d --name "$name" "${options[@]}" "$image" "$mode" "$port" "${PAUSE_US:-2000}" "${PERIOD_US:-10000}")
profiler=''
cleanup() {
  if [[ -n "$profiler" ]]; then kill -INT "$profiler" 2>/dev/null || true; wait "$profiler" 2>/dev/null || true; fi
  docker stop "$cid" >/dev/null 2>&1 || true
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
for ((i=0;i<100;i++)); do
  if docker logs "$cid" 2>&1 | grep -q '^READY'; then break; fi
  sleep .1
done
docker logs "$cid" 2>&1 | tee "$output/server.log"
grep -q '^READY' "$output/server.log"
pid=$(docker inspect --format '{{.State.Pid}}' "$cid")
[[ "$pid" =~ ^[1-9][0-9]*$ ]]
docker inspect "$cid" > "$output/container.json"
lscpu > "$output/lscpu.txt"
{
  echo "mode=$mode analysis=$analysis pid=$pid duration=$seconds rate=$rate warmup=$warmup"
  echo "server_cpuset=${CPUSET:-unrestricted} client_cpu=${CLIENT_CPU:-unrestricted}"
  uname -a
} | tee "$output/metadata.txt"
if [[ "$analysis" != baseline ]]; then
  # Preserve the exact container binary for symbol resolution; no host rebuild.
  mkdir -p "$output/symbols"
  docker cp "$cid:/usr/local/bin/trade_server" "$output/symbols/trade_server"
  opts=()
  collect=$analysis
  if [[ "$analysis" == hotspots ]]; then opts=(-knob sampling-mode=sw); fi
  if [[ "$analysis" == hotspots-hw ]]; then collect=hotspots; opts=(-knob sampling-mode=hw); fi
  vtune -collect "$collect" "${opts[@]}" -target-pid "$pid" -duration="$duration" \
    -search-dir "$output/symbols" -result-dir "$output/vtune_result" > "$output/vtune.log" 2>&1 &
  profiler=$!
  sleep "${ATTACH_WAIT:-5}"
  if ! kill -0 "$profiler" 2>/dev/null; then
    cat "$output/vtune.log"; echo 'VTune exited before benchmark' >&2; exit 1
  fi
fi
"${client[@]}" --port "$port" --seconds "$seconds" --rate "$rate" --warmup "$warmup" \
   --output "$output/latency.csv" | tee "$output/summary.txt"
if [[ -n "$profiler" ]]; then
  if ! wait "$profiler"; then profiler=''; cat "$output/vtune.log"; exit 1; fi
  profiler=''
  echo "Profile: $output/vtune_result"
fi
echo "Results: $output"
