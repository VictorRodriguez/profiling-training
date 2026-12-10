# Case Study 07 – Diagnosing MPI + OpenMP Performance Bugs

## Customer scenario

An HPC simulation runs a series of timesteps. MPI distributes work across ranks;
OpenMP parallelizes the local work inside each rank. The simulation produces the
same answer in all modes but scales poorly when the work is uneven or the local
threads serialize.

This is a synthetic, single-node teaching example, not a copy of a customer
application. It demonstrates **performance bugs**, not MPI deadlocks, data races,
or numerical correctness verification.

| Mode | MPI distribution | OpenMP accumulation |
|---|---|---|
| `good` | Balanced | Thread-local reduction |
| `imbalance` | Rank 0 receives half the global work | Thread-local reduction |
| `contention` | Balanced | One critical section per item |
| `bad` | Rank 0 receives half the global work | One critical section per item |

Every item executes the same deterministic integer kernel. Only its assignment
and synchronization strategy change. A global checksum verifies equivalence.

## 1. Build and establish an unprofiled baseline

On a Linux node with at least eight available physical cores for the default
four ranks × two threads (adjust the layout to fit the scheduler allocation):

```bash
# Ubuntu/Debian; use the site's module system instead on a cluster.
sudo apt-get install -y build-essential openmpi-bin libopenmpi-dev
make
make test                        # small, odd-sized workload; checks all modes
./run.sh good
./run.sh imbalance
./run.sh contention
./run.sh bad
```

The script defaults to Open MPI, four ranks and two threads per rank. The
launcher binds each rank to two cores; OpenMP binds threads within that allocation.
Use three or more ranks for the imbalance cases. Do not oversubscribe.

```bash
# Example: make a longer capture on a larger node
RANKS=4 OMP_NUM_THREADS=4 ITEMS=4000000 ITERATIONS=30 ./run.sh contention
# Intel MPI (load its compiler/runtime environment first):
make clean
make MPICC=mpiicx OMPFLAGS=-qopenmp
# Alternatively, Intel MPI's GCC-backed wrapper works with the default Makefile:
make clean
make MPICC=mpigcc
MPI_FLAGS='' I_MPI_PIN_DOMAIN=omp RANKS=4 OMP_NUM_THREADS=2 ./run.sh good
```

For other launchers, set `MPI_FLAGS` to the equivalent rank placement options
(the script splits the value on whitespace). Keep compiler/runtime consistent;
do not mix executables compiled for one MPI implementation with another.
On a job-managed cluster, get an allocation and adapt the launcher to local policy.

The program prints per-rank item counts, actual OpenMP team sizes, total local
compute time (including OpenMP synchronization), and time spent in the explicit
MPI barrier at each timestep. It also prints job wall time (max across ranks)
and a global checksum. Compare the checksum for the same item and iteration
counts, not between different workloads.

With 4 ranks and 4,000,000 items, the expected distribution is:

| Rank | Balanced | Imbalance |
|---|---:|---:|
| 0 | 1,000,000 | 2,000,000 |
| 1 | 1,000,000 | 666,667 |
| 2 | 1,000,000 | 666,667 |
| 3 | 1,000,000 | 666,666 |

Repeat unprofiled runs at least three times; report median wall time. Keep
rank/thread placement, total work, frequency policy and competing workloads fixed.
Profile separately, because collectors add overhead.

## 2. Collect with VTune on the allocated node

Load the installed VTune environment (adjust to your actual installation).

```bash
source /opt/intel/oneapi/vtune/latest/env/vars.sh
vtune -version
vtune -help collect
# Software-sampling CPU hotspots: no PMU requirement
ITERATIONS=40 ./run.sh imbalance hotspots
ITERATIONS=40 ./run.sh good hotspots
# Threading/wait analysis: isolate OpenMP contention
ITERATIONS=40 ./run.sh contention threading
ITERATIONS=40 ./run.sh good threading
# Optional hardware-assisted HPC analysis (supported platform/PMU required)
ITERATIONS=40 ./run.sh imbalance hpc
```

The script invokes `mpirun ... vtune -collect ... -trace-mpi ... -- ./hybrid ...`.
Using the MPI launcher on the outside profiles the ranks rather than just the
launcher process. VTune may append host-specific suffixes to result names.
Locate the actual results with `ls -d vtune_*/`, then open the desired result:

```bash
vtune-gui
# CLI equivalent for an actual result directory:
vtune -report summary -result-dir ./vtune_REPLACE_WITH_ACTUAL_NAME
```

In VTune GUI, create/open the recorded result. Use process/rank, thread,
function and call-stack grouping in Bottom-up; inspect the Timeline.
MPI/OpenMP-specific attribution depends on the runtime, VTune version and
collector. GCC/libgomp and Open MPI are fine for the synthetic baseline, but
some higher-level metrics are available only with supported MPI/OpenMP
runtimes (Intel MPI and Intel OpenMP are useful for richer attribution).
If the HPC analysis is unsupported on the CPU or the PMU is unavailable,
use Hotspots and Threading, alongside the program's per-rank timing.
Do not interpret an unsupported counter as zero.

## 3. Diagnose each bug

### A. MPI imbalance

1. Compare work counts and `compute_s` by rank.
2. Open the imbalance Hotspots/HPC result. Compare CPU time in `kernel` by
   rank and the timing of each rank entering and leaving `MPI_Barrier`.
3. Expect rank 0 to compute longer; the others spend more time waiting for it.
   MPI implementations can spin or block while waiting, so high CPU utilization
   alone does not imply useful work. MPI runtime symbols may vary.
4. Fix: balanced `partition()` distribution. Re-run `good`; compare barrier
   wait and job wall time with the same checksum.

### B. OpenMP lock contention

1. Compare the `contention` vs `good` unprofiled runs.
2. In Threading, inspect synchronization/wait time and CPU utilization.
   Drill into the call stack under `compute()`, looking for OpenMP critical
   or runtime lock/spin routines (e.g. libgomp).
3. Fix: replace per-item `omp critical` with `reduction(+:sum)`. Each thread
   accumulates locally and combines once at region end.
4. Re-collect and check that synchronization drops; compare wall time and checksum.

### C. Both bugs at once

Profile `bad`, then compare the isolated modes and `good`. Avoid attributing
all slowdown to the first hotspot; correcting one problem can expose another.

## 4. Customer evidence checklist

- Hardware, software, compiler, MPI runtime, rank/thread mapping, input size.
- Unprofiled wall time and checksum, before vs after.
- Per-rank work, compute and barrier time.
- VTune CPU time, MPI waits and synchronization call stacks (when available).
- Screenshots of rank/thread Timeline and Bottom-up; explain why the fix works.
- Optional scaling series (e.g. 3 vs 4 ranks, 1 vs 2 threads) within the allocation,
  keeping global work constant and avoiding oversubscription. A one-thread run
  will naturally hide thread-lock contention.

VTune is a performance profiler; verify correctness with application tests and
use an MPI correctness checker or thread sanitizer for suspected correctness bugs.

## References

- [Intel VTune: Profiling MPI applications](https://www.intel.com/content/www/us/en/docs/vtune-profiler/cookbook/2025-4/profiling-mpi-applications.html)
- [Intel VTune: Command-line analysis types](https://www.intel.com/content/www/us/en/docs/vtune-profiler/user-guide/2026-0/running-command-line-analysis.html)
