#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
dir=$(mktemp -d)
pid=''
cleanup() {
  if [[ -n "$pid" ]]; then kill "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
  rm -rf "$dir"
}
trap cleanup EXIT
port=${PORT:-19091}
make -s
for mode in bad good; do
  ./trade_server "$mode" "$port" > "$dir/server.log" 2>&1 &
  pid=$!
  for ((i=0; i<50; i++)); do
    grep -q '^READY' "$dir/server.log" && break
    kill -0 "$pid" || { cat "$dir/server.log"; exit 1; }
    sleep .1
  done
  grep -q '^READY' "$dir/server.log"
  python3 client.py --port "$port" --seconds 1 --rate 500 --warmup .1 --output "$dir/$mode.csv"
  kill "$pid"; wait "$pid" || true; pid=''
done
python3 - "$dir" <<'PY'
import csv, pathlib, sys
for mode in ("bad", "good"):
    with (pathlib.Path(sys.argv[1]) / f"{mode}.csv").open() as f:
        rows = list(csv.DictReader(f))
    assert len(rows) == 500
    assert all(int(r["rtt_ns"]) > 0 and int(r["scheduled_latency_ns"]) >= int(r["rtt_ns"]) for r in rows)
print("PASS: both servers return correct request IDs and latency samples.")
PY
