#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
export RANKS=3 OMP_NUM_THREADS=2 ITEMS=100003 ITERATIONS=2
expected=''
for mode in good imbalance contention bad; do
    result=$(./run.sh "$mode")
    echo "$result"
    actual=$(sed -n 's/.*checksum=\([0-9a-f]*\)$/\1/p' <<< "$result")
    [[ -n "$actual" ]]
    if [[ -z "$expected" ]]; then expected=$actual; fi
    [[ "$actual" == "$expected" ]] || { echo 'Checksum mismatch' >&2; exit 1; }
done
echo 'PASS: all four modes perform identical global computation.'
