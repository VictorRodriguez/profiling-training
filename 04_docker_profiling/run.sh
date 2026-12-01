#!/usr/bin/env bash
# Run on the Linux Docker host after loading the VTune environment.
set -euo pipefail

image=${IMAGE:-profiling-mem-hog}
array_size=${ARRAY_SIZE_MB:-128}
passes=${PASSES:-6600}
target_comm=${TARGET_COMM:-mem_hog}
roi_begin=${ROI_BEGIN:-ROI_BEGIN}
roi_end=${ROI_END:-ROI_END}
begin_pass=${ROI_BEGIN_PASS:-6000}
end_pass=${ROI_END_PASS:-6500}
result="$PWD/vtune_mem_runss_$(date +%Y%m%d_%H%M%S)_$$"

for value in "$array_size" "$passes"; do
  if [[ ! "$value" =~ ^[1-9][0-9]*$ ]]; then
    printf 'ARRAY_SIZE_MB and PASSES must be positive integers.\n' >&2
    exit 2
  fi
done
if [[ "$roi_begin" == "$roi_end" ]]; then
  printf 'Use different strings for ROI_BEGIN and ROI_END.\n' >&2
  exit 2
fi

if ! command -v docker >/dev/null; then
  printf 'Docker is required on the host.\n' >&2
  exit 1
fi

if ! vtune_bin=$(type -P vtune); then
  printf 'VTune was not found. Load its environment and rerun this script.\n' >&2
  exit 1
fi

vtune_command=("$vtune_bin")
if (( EUID != 0 )); then
  sudo -v
  vtune_command=(sudo -- "$vtune_bin")
fi

cid=''
collector_pid=''
cleanup() {
  if [[ -n "$collector_pid" ]]; then
    "${vtune_command[@]}" -command stop -r "$result" >/dev/null 2>&1 || true
  fi
  if [[ -n "$cid" ]]; then
    docker rm -f "$cid" >/dev/null 2>&1 || true
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

docker_command=(docker run -d --cap-add=SYS_PTRACE
  -e "ARRAY_SIZE_MB=$array_size" -e "PASSES=$passes")

if [[ "${MEM_HOG_DEMO:-0}" == 1 ]]; then
  for value in "$begin_pass" "$end_pass"; do
    if [[ ! "$value" =~ ^[1-9][0-9]*$ ]]; then
      printf 'ROI_BEGIN_PASS and ROI_END_PASS must be positive integers.\n' >&2
      exit 2
    fi
  done
  if (( begin_pass >= end_pass || end_pass >= passes )); then
    printf 'Choose ROI_BEGIN_PASS < ROI_END_PASS < PASSES.\n' >&2
    exit 2
  fi

  # Override the entrypoint for this run of the existing demo image.
  # Keep the same mem_hog process running through warm-up and the ROI.
  demo_wrapper=$(cat <<'DEMO_WRAPPER'
set -o pipefail
/usr/local/bin/mem_hog | while IFS= read -r line; do
  printf '%s\n' "$line"
  case "$line" in
    "iteration $ROI_BEGIN_PASS done"|"iteration $ROI_BEGIN_PASS done "*) printf '%s\n' "$ROI_BEGIN" ;;
    "iteration $ROI_END_PASS done"|"iteration $ROI_END_PASS done "*) printf '%s\n' "$ROI_END" ;;
  esac
done
DEMO_WRAPPER
)
  docker_command+=(--entrypoint /bin/bash
    -e "ROI_BEGIN_PASS=$begin_pass" -e "ROI_END_PASS=$end_pass"
    -e "ROI_BEGIN=$roi_begin" -e "ROI_END=$roi_end"
    "$image" -c "$demo_wrapper")
else
  docker_command+=("$image")
fi

cid=$("${docker_command[@]}")
printf 'Started container %s\n' "$cid"

# Attach to the workload process, which must be alive during warm-up.
pid=''
for attempt in {1..20}; do
  processes=$(docker top "$cid" -o pid,comm 2>/dev/null) || break
  pid=$(awk -v target="$target_comm" '$2 == target { print $1; exit }' <<< "$processes")
  [[ -n "$pid" ]] && break
  sleep 0.25
done

if [[ -z "$pid" ]]; then
  printf 'Could not find a host PID for %s. Container output follows.\n' "$target_comm" >&2
  docker logs --tail 10 "$cid" >&2 || true
  exit 1
fi

printf 'Attaching VTune to %s (host PID %s) in paused mode.\n' "$target_comm" "$pid"
"${vtune_command[@]}" -collect-with runss -knob cpu-samples-mode=stack \
  -target-pid "$pid" -start-paused -r "$result" &
collector_pid=$!

collector_ready=false
for attempt in {1..40}; do
  if "${vtune_command[@]}" -command status -r "$result" >/dev/null 2>&1; then
    collector_ready=true
    break
  fi
  sleep 0.25
done
if [[ "$collector_ready" == false ]]; then
  printf 'VTune did not become ready to receive ROI commands.\n' >&2
  exit 1
fi

# Follow only live output. Replaying a begin marker from before VTune was
# ready would make the report look as though it captured the whole ROI.
printf 'Waiting for live marker "%s".\n' "$roi_begin"
roi_active=false
roi_complete=false
while IFS= read -r line; do
  if [[ "$line" == "$roi_end" ]]; then
    if [[ "$roi_active" == false ]]; then
      printf 'Saw ROI end before a live begin marker.\n' >&2
      exit 1
    fi
    printf '%s\n' "$line"
    "${vtune_command[@]}" -command stop -r "$result"
    roi_complete=true
    break
  fi
  if [[ "$roi_active" == false && "$line" == "$roi_begin" ]]; then
    printf '%s\n' "$line"
    "${vtune_command[@]}" -command resume -r "$result"
    roi_active=true
  fi
done < <(docker logs --follow --tail 0 "$cid" 2>&1)

if [[ "$roi_complete" == false ]]; then
  printf 'Container log stream ended before both live ROI markers were captured.\n' >&2
  docker logs --tail 10 "$cid" >&2 || true
  exit 1
fi

wait "$collector_pid"
collector_pid=''
"${vtune_command[@]}" -report hotspots -r "$result"
printf 'VTune result directory: %s\n' "$result"

workload_status=$(docker wait "$cid")
if [[ "$workload_status" != 0 ]]; then
  printf 'Container exited with status %s.\n' "$workload_status" >&2
  docker logs --tail 10 "$cid" >&2 || true
  exit 1
fi

