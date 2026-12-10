#!/usr/bin/env bash
set -euo pipefail

die() { echo "$*" >&2; exit 2; }
[[ -n ${SLURM_JOB_ID:-} && $# == 5 ]] || die 'Submit this job with scripts/discovery/submit.sh.'
backend=$1 nodes=$2 ranks=$3 threads=$4 job_dir=$5
[[ ${SLURM_JOB_NUM_NODES:-} == "$nodes" && ${SLURM_NTASKS:-} == "$ranks" &&
   ${SLURM_CPUS_PER_TASK:-} == "$threads" ]] || die 'Slurm allocation differs from the requested layout.'

benchmark=${NBODY_BENCHMARK:-0}
[[ "$benchmark" =~ ^[01]$ ]] || die 'NBODY_BENCHMARK must be 0 or 1.'
trajectory=${NBODY_TRAJECTORY:-$((1 - benchmark))}
[[ "$trajectory" =~ ^[01]$ ]] || die 'NBODY_TRAJECTORY must be 0 or 1.'
benchmark_trajectory=${NBODY_BENCHMARK_TRAJECTORY:-0}
[[ "$benchmark_trajectory" =~ ^[01]$ ]] || die 'NBODY_BENCHMARK_TRAJECTORY must be 0 or 1.'
(( ! benchmark || ! trajectory || benchmark_trajectory )) ||
    die 'Benchmarks require trajectory output to be disabled unless NBODY_BENCHMARK_TRAJECTORY=1.'
repetitions=${NBODY_REPETITIONS:-1}
base_workers=${NBODY_BASE_WORKERS:-1}
for value in "$repetitions" "$base_workers"; do
    [[ "$value" =~ ^[1-9][0-9]{0,8}$ ]] || die 'Repetitions and base workers must be positive integers.'
done
scaling=${NBODY_SCALING:-fixed}
case_name=${NBODY_CASE:-}
[[ "$scaling" == fixed || "$scaling" == weak ]] || die 'NBODY_SCALING must be fixed or weak.'
if [[ "$scaling" == weak && ( "$benchmark" != 1 || -z "$case_name" ) ]]; then
    die 'Weak scaling requires NBODY_BENCHMARK=1 and a named NBODY_CASE.'
fi

sim=${NBODY_BUILD_DIR:?Submit with submit.sh}/nbody_sim
[[ -x "$sim" ]] || die "Simulator unavailable: $sim"
attempt=$(mktemp -d "$job_dir/attempt-$SLURM_JOB_ID.XXXXXXXX")
echo "Attempt results: $attempt"
if [[ -n "$case_name" ]]; then
    # Select one complete simulation, including any particle and visualization blocks.
    # For weak scaling, adjust only its explicit generated particle count.
    awk -v target="$case_name" -v scaling="$scaling" -v workers="$((ranks * threads))" \
        -v base="$base_workers" '
        function flush(  i, n, scaled) {
            if (name != target) return
            matches++
            if (scaling == "weak") {
                if (mode != "random" || manual || particles !~ /^[0-9]+$/ || particles < 2) exit 3
                n = particles + 0
                scaled = (1 + sqrt(1 + 4 * n * (n - 1) * workers / base)) / 2
                if (scaled < 2) scaled = 2
                lines[particle_line] = sprintf("particles = %.0f", int(scaled + 0.5))
            }
            for (i = 1; i <= length_block; i++) print lines[i]
        }
        {
            clean = $0
            if (NR == 1) sub(/^\357\273\277/, "", clean)
            sub(/[#;].*$/, "", clean)
            gsub(/^[[:space:]]+|[[:space:]]+$/, "", clean)
            if (clean == "[simulation]") {
                flush()
                name = mode = particles = ""
                length_block = manual = particle_line = 0
                active = settings = 1
            } else if (clean ~ /^\[/) {
                settings = 0
                if (clean == "[particle]") manual = 1
            }
            if (!active) next
            lines[++length_block] = $0
            if (!settings) next
            split(clean, field, "=")
            key = field[1]
            sub(/[[:space:]]+$/, "", key)
            value = field[2]
            sub(/^[[:space:]]+/, "", value)
            if (key == "name") name = value
            if (key == "mode") mode = value
            if (key == "particles") { particles = value; particle_line = length_block }
        }
        END {
            flush()
            if (matches != 1) exit 4
        }
    ' "$job_dir/input.ini" > "$attempt/effective.ini" ||
        die 'Case must match exactly once. Weak scaling requires random mode, explicit particles >= 2, and no manual particles.'
else
    cp -- "$job_dir/input.ini" "$attempt/effective.ini"
fi

export OMP_NUM_THREADS="$threads" OMP_THREAD_LIMIT="$threads" OMP_DYNAMIC=FALSE
export OMP_PLACES=cores OMP_PROC_BIND=close
# Override inherited affinity extensions so ranks use the masks Slurm grants.
unset GOMP_CPU_AFFINITY KMP_AFFINITY OMP_DISPLAY_AFFINITY
plugin=none
if [[ "$backend" == mpi || "$backend" == hybrid ]]; then
    plugin=${NBODY_MPI_PLUGIN:?Set the verified MPI launch plugin}
fi
step=(srun --exact --kill-on-bad-exit=1 "--mpi=$plugin" "--nodes=$nodes" "--ntasks=$ranks"
      "--cpus-per-task=$threads" --threads-per-core=1 --distribution=cyclic:block --cpu-bind=verbose,cores)
args=(--config "$attempt/effective.ini" --backend "$backend")
if [[ "$backend" == openmp || "$backend" == hybrid ]]; then args+=(--threads "$threads"); fi
if (( benchmark )); then args+=(--benchmark); fi
if (( ! trajectory )); then args+=(--no-trajectory); fi

{
    date -u
    printf 'job=%s\nnodes=%s\nranks=%s\nthreads_per_rank=%s\nallocated_cpus_per_node=%s\nallocated_tasks_per_node=%s\nnodelist=%s\n' \
        "$SLURM_JOB_ID" "$nodes" "$ranks" "$threads" "${SLURM_JOB_CPUS_PER_NODE:-unknown}" \
        "${SLURM_TASKS_PER_NODE:-unknown}" "${SLURM_JOB_NODELIST:-unknown}"
    printf 'backend=%s\nmpi_plugin=%s\nrepetitions=%s\nbenchmark=%s\ntrajectory=%s\ncase=%s\nscaling=%s\nbase_workers=%s\n' \
        "$backend" "$plugin" "$repetitions" "$benchmark" "$trajectory" "$case_name" "$scaling" "$base_workers"
    printf 'OMP_NUM_THREADS=%s\nOMP_THREAD_LIMIT=%s\nOMP_DYNAMIC=%s\nOMP_PLACES=%s\nOMP_PROC_BIND=%s\nUCX_TLS=%s\n' \
        "$OMP_NUM_THREADS" "$OMP_THREAD_LIMIT" "$OMP_DYNAMIC" "$OMP_PLACES" "$OMP_PROC_BIND" "${UCX_TLS:-}"
    printf 'command:'; printf ' %q' "${step[@]}" "$sim" "${args[@]}"; printf '\n'
    printf 'benchmark_csv_per_repetition=%s\n' "$benchmark"
    if [[ "$backend" == cuda ]]; then
        printf 'gpu_type=%s\n' "${NBODY_GPU_TYPE:-any}"
    fi
    sha256sum "$sim" "$attempt/effective.ini"
    srun --version
    scontrol show job -o "$SLURM_JOB_ID" || true
    if type module >/dev/null 2>&1; then module list; fi
    if command -v "${CXX:-c++}" >/dev/null; then "${CXX:-c++}" --version || true; fi
    if command -v mpirun >/dev/null; then
        mpirun --version || true
    elif command -v mpiexec >/dev/null; then
        mpiexec --version || true
    fi
    ldd "$sim" || true
} > "$attempt/environment.txt" 2>&1
if [[ -r "${NBODY_BUILD_DIR}/build-environment.txt" ]]; then
    cp -- "${NBODY_BUILD_DIR}/build-environment.txt" "$attempt/"
fi
srun --exact --mpi=none "--nodes=$nodes" "--ntasks=$nodes" --cpus-per-task=1 --label \
    --distribution=cyclic:block --threads-per-core=1 --cpu-bind=cores \
    bash -c 'hostname; lscpu; grep "^MemTotal:" /proc/meminfo' > "$attempt/hardware.txt" 2>&1
if [[ "$backend" == cuda ]]; then
    "${step[@]}" bash -c 'printf "CUDA_VISIBLE_DEVICES=%s\n" "${CUDA_VISIBLE_DEVICES:-unset}"; nvidia-smi -L || true' \
        >> "$attempt/hardware.txt" 2>&1
fi
if [[ "$plugin" != none ]]; then
    # Check the actual communicator before a misconfigured launch could write trajectories.
    "${step[@]}" "$sim" --backend mpi --steps 0 --benchmark --no-trajectory \
        > "$attempt/mpi-probe.out" 2> "$attempt/mpi-probe.err" ||
        die "MPI launch probe failed. See $attempt/mpi-probe.err"
    [[ $(grep -cx "MPI processes: $ranks" "$attempt/mpi-probe.out") == 1 &&
       $(grep -c '^MPI processes:' "$attempt/mpi-probe.out") == 1 ]] ||
        die "MPI launch did not produce a single $ranks-rank communicator. See $attempt/mpi-probe.out"
fi

for ((rep = 1; rep <= repetitions; ++rep)); do
    printf -v name 'rep-%04d' "$rep"
    directory="$attempt/$name"
    mkdir -- "$directory"
    rep_args=("${args[@]}")
    if (( benchmark )); then rep_args+=(--benchmark-csv "$directory/benchmark.csv"); fi
    echo "Running $directory"
    if (cd -- "$directory" && "${step[@]}" "$sim" "${rep_args[@]}") \
        > "$directory/stdout.log" 2> "$directory/stderr.log"; then
        echo 0 > "$directory/exit-status.txt"
    else
        status=$?
        echo "$status" > "$directory/exit-status.txt"
        echo "Repetition failed. See $directory/stderr.log" >&2
        exit "$status"
    fi
done
