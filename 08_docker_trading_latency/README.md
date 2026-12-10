# Case Study 08 – Diagnosing Tail Latency in a Containerized Trading Service

## Customer scenario

A low-latency application receives a request, reads shared order-book state,
and returns a response. A background thread periodically builds and publishes
a snapshot. Average latency and CPU utilization can look acceptable while
p99 latency is unacceptable.

This lab is a **synthetic** local TCP request/response service, not a trading
strategy, real exchange, NIC, FPGA or kernel-bypass simulation. It isolates a
host-observable synchronization bottleneck before progressing to real hardware.

| Mode | Behavior | Expected symptom |
|---|---|---|
| `bad` | Snapshot preparation sleeps for 2 ms **under** the order-book mutex | Requests periodically block; high p95/p99 |
| `good` | Same preparation and update frequency, but preparation happens **outside** the mutex | Short critical section; lower tail latency |

The request handler is single-threaded; a maintenance thread is the competing
thread. Responses contain the original request ID and the observed book version.
The client validates IDs and records every measured round trip.

## 1. Configure the lab

Linux host, Docker Engine, Python 3, GCC/make (for a native smoke test), and a
working VTune installation on the host.

```bash
# Ubuntu / Debian example; use your organization's approved Docker installation.
sudo apt-get install -y docker.io python3 build-essential
# Native C + Python test; no Docker or VTune needed:
make test
# Container image, including native debug symbols:
make build
```

Use native Linux Docker and an available loopback port (default 19090).
The container uses host networking to simplify the network path and binds
only to 127.0.0.1. This also excludes Docker bridge/NAT overhead. Do not expose
this teaching server on a public network.

Inspect topology first:

```bash
lscpu -e=CPU,CORE,SOCKET,NODE,ONLINE
```

Choose allowed CPUs on separate physical cores. For example, **only if these
are valid distinct cores on your host**, use `CPUSET=2,3 CLIENT_CPU=4` for
both variants (two server threads allowed on CPUs 2 and 3, client on CPU 4).
CPUSET constrains the container, not each individual thread. For real
single-core trading deployments, test the customer's actual affinity policy
separately. Keep enabled cores, frequency governor, Turbo, NUMA placement,
network mode, and isolation consistent. Record other system load before testing.

## 2. Measure unprofiled baseline

```bash
./run.sh bad baseline
./run.sh good baseline
# Optional example using valid CPU IDs from lscpu:
CPUSET=2,3 CLIENT_CPU=4 SECONDS_TO_RUN=30 RATE=1000 ./run.sh bad baseline
CPUSET=2,3 CLIENT_CPU=4 SECONDS_TO_RUN=30 RATE=1000 ./run.sh good baseline
```

The script starts a uniquely named disposable container, checks readiness,
records the host PID via `docker inspect`, runs the host client, and stops
only the container it started. It writes a separate result directory per run.

| File | Contents |
|---|---|
| `latency.csv` | Every sample: scheduled, send, receive timestamps; RTT and scheduled latency (ns); book version |
| `latency.json`, `summary.txt` | Sample count, achieved request rate, elapsed time, p50/p95/p99/p99.9/max (µs) |
| `container.json`, `lscpu.txt`, `metadata.txt`, `server.log` | Configuration and environment |
| `vtune_result/`, `vtune.log`, `symbols/` | Profile and matching binary, only for profiled runs |

The client sends 1,000 requests/s by default, for 15 s nominally after a 2 s
warmup: 15,000 samples. It uses a monotonic high-resolution clock and a
persistent TCP connection with Nagle disabled. RTT is measured at the client
from before send to after full reply receipt. Percentiles use nearest rank.
The p99 is the latency at or below which approximately 99% of samples fall.

**Measurement caveat:** the client has one request outstanding at a time;
if an earlier response is late, later requests cannot be sent on schedule.
It also records scheduled-to-completion latency and send lateness to reveal
this coordinated-omission risk. These are not a substitute for true open-loop,
concurrent load generation when validating production latency at saturation.
Check achieved vs target rate. Python scheduling and the Linux loopback
stack introduce noise; this is a demonstration of millisecond stalls, not a
nanosecond-precision benchmark.

Run at least five paired baseline trials; compare p50/p99/p99.9 and throughput.
Avoid comparing maximums from unequal sample sizes; p99.9 needs many samples.
Change only the lock scope, not the offered rate or placement.
Use the unprofiled trials for latency numbers.

## 3. Profile the container from the host with Intel VTune

```bash
source /opt/intel/oneapi/vtune/latest/env/vars.sh  # adjust path
vtune -version
vtune -help collect

# Most useful for the injected performance bug:
./run.sh bad threading
./run.sh good threading

# CPU sampling: useful to see CPU hotspots, but blocked threads may use little CPU
./run.sh bad hotspots
./run.sh good hotspots

# Optional PMU-assisted sampling on supported hosts:
./run.sh bad hotspots-hw
```

VTune is installed on the **host**, not in the workload image. The binary is
the Docker ENTRYPOINT (PID 1 in its namespace), so `.State.Pid` is its host
PID, which the script passes to VTune via `-target-pid`. With an arbitrary
application whose entrypoint is a wrapper, instead find the actual process via
`docker top <container> -eo pid,ppid,comm,args` on the host.

For user-mode Hotspots/Threading the sample container is launched with
`--cap-add=SYS_PTRACE`. Host process permissions (e.g. ptrace policy) and the
collector's permissions must also allow the attach. Follow local security policy;
do not relax host security globally or use a privileged container as a default.
Hardware sampling requires supported PMU access on the host. On older CPUs or
VMs lacking hardware sampling, use software Hotspots/Threading. Check the
installed VTune version's help/self-checker and the collection log if a
collector is not supported.

The script starts collection, waits briefly for attach, and runs the measured
traffic while the collection is active. Default collection is deliberately
longer than nominal warmup + test. If the workload overruns, increase
`PROFILE_DURATION`; check VTune log and timeline to verify the actual overlap.
Profile output includes some idle/warmup time. For precise isolation, select
the active traffic interval in the timeline.

### Manual attach (optional, for adapting to a customer container)

Terminal 1:

```bash
docker run --rm --name trade-manual --network host --cap-add=SYS_PTRACE \
    profiling-trading-latency bad
```

Terminal 2:

```bash
pid=$(docker inspect -f '{{.State.Pid}}' trade-manual)
docker top trade-manual -eo pid,ppid,comm,args
mkdir -p symbols
docker cp trade-manual:/usr/local/bin/trade_server symbols/trade_server
vtune -collect threading -target-pid "$pid" -duration=25 \
    -search-dir "$PWD/symbols" -result-dir vtune_trade_manual
```

While collection is running, terminal 3:

```bash
python3 client.py --seconds 15 --rate 1000 --output results/manual/latency.csv
```

After collection finishes, use Ctrl+C in terminal 1 or
`docker stop trade-manual` to stop the sample container.

## 4. Identify the root cause

| Observation | Where to look |
|---|---|
| p99 jumps while throughput remains near target | Baseline CSV/JSON; plot latency vs elapsed sample time |
| Low CPU utilization, yet slow requests | VTune Threading: wait time and thread timeline |
| Request handler blocked | Bottom-up / call stack under `process_request`, mutex/futex synchronization |
| Lock holder is sleeping | Maintenance thread stack under `maintenance_thread` / `prepare_snapshot` |
| Fix removes periodic blocking | Compare good vs bad Threading timelines and unprofiled percentiles |

In `bad`, the worker attempts to lock the shared book mutex while the
maintenance thread is performing slow preparation. The request cannot
progress until the mutex becomes available. The fixed mode preserves the
work but narrows the mutex scope to the state publication itself.

Open the `vtune_result` with VTune GUI (`vtune-gui`) and go to Threading
Bottom-up and Timeline. Look at the wait stacks and blocking/blocked threads.
System call or runtime attribution varies with the installed collector,
symbols, and permissions; VTune may not directly identify the lock owner
in every collection. Source inspection and controlled A/B comparison
complete the causal evidence. CPU Hotspots alone can miss the primary bug
because sleeping threads consume little CPU.

For a real customer's binary without source, use exported/unstripped
symbols or matching debug files if available. A stripped executable may only
yield module/address-level evidence. Provide the module, address and stack to
the application owner rather than claiming a specific source-code defect.

## 5. Extend to a real trading deployment

Keep request latency instrumentation (e.g., application/exchange timestamps)
independent of the profiler. VTune can attribute CPU execution, scheduling
and synchronization, but does not automatically measure individual
transactions or prove CPU→NIC→FPGA end-to-end latency. Start with a repeatable
baseline, then investigate additional suspected causes: CPU migrations,
context switches, IRQ interference, CPU quota throttling, cache misses,
NUMA locality, page faults and frequency changes. Run one experiment at a
time and report effective CPU affinity and workload rate with every result.

Optional host-side corroboration on a supported machine:

```bash
# Use actual host PID during a separate collection
perf stat -e task-clock,context-switches,cpu-migrations,page-faults,cycles,instructions \
  -p "$pid" -- sleep 15
```

For cgroup CPU quotas, record `cpu.stat` before/after from the actual
container cgroup; do not mistake all scheduling delay for quota throttling.

## References

- [Intel VTune: Profiling Docker containers](https://www.intel.com/content/www/us/en/docs/vtune-profiler/cookbook/2025-4/profiling-in-docker-container.html)
- [Intel VTune: Run on host to profile a container](https://www.intel.com/content/www/us/en/docs/vtune-profiler/user-guide/2025-4/container-option-3.html)
- [Intel VTune: Command-line analysis types](https://www.intel.com/content/www/us/en/docs/vtune-profiler/user-guide/2026-0/running-command-line-analysis.html)
