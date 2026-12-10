#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<EOF
Usage: bash $0 BACKEND NODES RANKS THREADS CONFIG [sbatch options]
Backends: serial, openmp, mpi, hybrid, cuda
Environment: NBODY_MPI_PLUGIN, NBODY_RESULTS_DIR, NBODY_BUILD_DIR,
             NBODY_BENCHMARK, NBODY_TRAJECTORY, NBODY_REPETITIONS,
             NBODY_CASE, NBODY_SCALING, NBODY_BASE_WORKERS, NBODY_GPU_TYPE,
             NBODY_BENCHMARK_TRAJECTORY
EOF
}
if [[ ${1:-} == --help ]]; then usage; exit 0; fi
if (( $# < 5 )); then usage >&2; exit 2; fi

backend=$1 nodes=$2 ranks=$3 threads=$4 config=$5
shift 5
die() { echo "$*" >&2; exit 2; }
for value in "$nodes" "$ranks" "$threads"; do
    [[ "$value" =~ ^[1-9][0-9]{0,8}$ ]] || die 'Nodes, ranks, and threads must be positive decimal integers.'
done
gpu=()
case "$backend" in
    serial) (( nodes == 1 && ranks == 1 && threads == 1 )) || die 'Serial requires 1 node, 1 rank, and 1 thread.' ;;
    openmp) (( nodes == 1 && ranks == 1 )) || die 'OpenMP requires 1 node and 1 rank.' ;;
    mpi) (( threads == 1 )) || die 'MPI requires 1 thread per rank.' ;;
    hybrid) ;;
    cuda)
        (( nodes == 1 && ranks == 1 && threads == 1 )) || die 'CUDA requires 1 node, 1 rank, and 1 host thread.'
        [[ ${NBODY_SCALING:-fixed} == fixed ]] || die 'CUDA supports fixed-size jobs on one GPU.'
        gpu_type=${NBODY_GPU_TYPE:-}
        [[ -z "$gpu_type" || "$gpu_type" =~ ^[a-zA-Z0-9_+-]+$ ]] || die 'NBODY_GPU_TYPE must be a Slurm GPU type.'
        gpu=("--gres=gpu${gpu_type:+:$gpu_type}:1")
        ;;
    *) die 'Backend must be serial, openmp, mpi, hybrid, or cuda.' ;;
esac
(( ranks >= nodes )) || die 'Allocate at least one rank per node.'
if [[ "$backend" == mpi || "$backend" == hybrid ]]; then
    [[ ${NBODY_MPI_PLUGIN:-} =~ ^[a-zA-Z0-9_+-]+$ && "$NBODY_MPI_PLUGIN" != none ]] ||
        die 'Set NBODY_MPI_PLUGIN to the verified srun plugin for your MPI build.'
fi

repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
config=$(realpath -e -- "$config") || die 'Config file does not exist.'
[[ -f "$config" && -r "$config" ]] || die 'Config must be a readable file.'
NBODY_BUILD_DIR=$(realpath -e -- "${NBODY_BUILD_DIR:-"$repo/build/discovery"}") ||
    die 'Build directory does not exist. Run scripts/discovery/build.sh first.'
export NBODY_BUILD_DIR
[[ -x "$NBODY_BUILD_DIR/nbody_sim" ]] || die "Build the Linux simulator first in $NBODY_BUILD_DIR."
root=${NBODY_RESULTS_DIR:-"$repo/build/discovery-results"}
mkdir -p -- "$root"
root=$(realpath -e -- "$root")
job_dir=$(mktemp -d "$root/$backend.XXXXXXXX")
cp -- "$config" "$job_dir/input.ini"
printf '%s\n' "$config" > "$job_dir/input-source.txt"
per_node=$(( (ranks + nodes - 1) / nodes ))

# Keep the request and launcher dimensions together. Extra options supply site policy.
cd -- "$repo"
job_id=$(sbatch "$@" --parsable --export=ALL --job-name="nbody-$backend" --chdir="$repo" \
    "${gpu[@]}" \
    --nodes="$nodes" --ntasks="$ranks" --ntasks-per-node="$per_node" --cpus-per-task="$threads" \
    --threads-per-core=1 --output="$job_dir/slurm-%j.out" --error="$job_dir/slurm-%j.err" \
    --open-mode=append "$repo/scripts/discovery/run.slurm" "$backend" "$nodes" "$ranks" "$threads" "$job_dir") || {
    status=$?
    printf 'sbatch exited with status %s. Results directory: %s\n' "$status" "$job_dir" >&2
    exit "$status"
}
printf 'Job %s\nResults %s\n' "$job_id" "$job_dir"
