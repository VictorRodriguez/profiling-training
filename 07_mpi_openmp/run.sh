#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
mode=${1:-good}
analysis=${2:-baseline}
ranks=${RANKS:-4}
export OMP_NUM_THREADS=${OMP_NUM_THREADS:-2}
export OMP_PROC_BIND=${OMP_PROC_BIND:-close}
export OMP_PLACES=${OMP_PLACES:-cores}
# Open MPI default. For Intel MPI use MPI_FLAGS='' and configure I_MPI_PIN_DOMAIN=omp.
read -r -a flags <<< "${MPI_FLAGS---map-by slot:PE=$OMP_NUM_THREADS --bind-to core}"
make -s
case "$analysis" in
  baseline) prefix=() ;;
  hotspots) prefix=(vtune -collect hotspots -knob sampling-mode=sw -trace-mpi) ;;
  threading) prefix=(vtune -collect threading -trace-mpi) ;;
  hpc) prefix=(vtune -collect hpc-performance -trace-mpi) ;;
  *) echo 'Analysis must be baseline|hotspots|threading|hpc' >&2; exit 2 ;;
esac
if [[ "$analysis" != baseline ]]; then
  command -v vtune >/dev/null || { echo 'Load the VTune environment first.' >&2; exit 1; }
  prefix+=(-result-dir "$PWD/vtune_${mode}_${analysis}_$(date +%Y%m%d_%H%M%S)_$$" --)
fi
mpirun -n "$ranks" "${flags[@]}" "${prefix[@]}" ./hybrid "$mode" "${ITEMS:-4000000}" "${ITERATIONS:-8}"
