#!/usr/bin/env python3
"""Local one-in-flight latency benchmark; saves every measured request."""
import argparse
import csv
import json
import math
import socket
import struct
import time
from pathlib import Path


def read_exact(sock, n):
    chunks = bytearray()
    while len(chunks) < n:
        data = sock.recv(n - len(chunks))
        if not data:
            raise ConnectionError("Server disconnected")
        chunks.extend(data)
    return chunks


def exchange(sock, seq):
    sock.sendall(struct.pack("<Q", seq))
    reply, version = struct.unpack("<QQ", read_exact(sock, 16))
    if reply != seq:
        raise ValueError(f"Response mismatch: {seq} != {reply}")
    return version


def percentiles(ns):
    ordered = sorted(ns)
    return {key: round(ordered[math.ceil(p * len(ordered))-1] / 1000, 3)
            for key, p in (("p50_us", .50), ("p95_us", .95), ("p99_us", .99),
                           ("p999_us", .999), ("max_us", 1))}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--port", type=int, default=19090)
    p.add_argument("--seconds", type=float, default=15)
    p.add_argument("--rate", type=int, default=1000, help="target requests/s")
    p.add_argument("--warmup", type=float, default=2)
    p.add_argument("--output", type=Path, default=Path("latency.csv"))
    args = p.parse_args()
    if not (0 < args.seconds <= 3600 and 0 < args.rate <= 100000 and 0 <= args.warmup <= 60):
        p.error("seconds/rate/warmup out of range")
    count = int(args.seconds * args.rate)
    if not 1 <= count <= 5_000_000:
        p.error("require 1..5M samples")
    rows = []
    with socket.create_connection(("127.0.0.1", args.port), timeout=5) as sock:
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        end = time.perf_counter() + args.warmup
        seq = 0
        while time.perf_counter() < end:
            exchange(sock, seq)
            seq += 1
            time.sleep(1 / args.rate)
        start = time.perf_counter_ns()
        for i in range(count):
            planned = start + i * 1_000_000_000 // args.rate
            now = time.perf_counter_ns()
            if now < planned:
                time.sleep((planned-now)/1e9)
            sent = time.perf_counter_ns()
            version = exchange(sock, seq+i)
            done = time.perf_counter_ns()
            rows.append((i, planned-start, sent-start, done-start, done-sent,
                         done-planned, sent-planned, version))
        elapsed = (time.perf_counter_ns()-start) / 1e9
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(("sample", "planned_ns", "sent_ns", "done_ns", "rtt_ns",
                         "scheduled_latency_ns", "send_lateness_ns", "book_version"))
        writer.writerows(rows)
    summary = {
        "samples": len(rows), "target_rps": args.rate,
        "achieved_rps": round(len(rows)/elapsed, 2), "elapsed_s": round(elapsed, 3),
        "rtt": percentiles([r[4] for r in rows]),
        "scheduled_latency": percentiles([r[5] for r in rows]),
        "send_lateness": percentiles([r[6] for r in rows]),
    }
    print(json.dumps(summary, indent=2))
    args.output.with_suffix(".json").write_text(json.dumps(summary, indent=2)+"\n")


if __name__ == "__main__":
    main()
