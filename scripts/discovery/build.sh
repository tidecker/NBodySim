#!/usr/bin/env bash
set -euo pipefail

repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
action=${1:-all}
build=${2:-"$repo/build/discovery"}
case "$action" in build|test|all) ;; *) echo "Usage: $0 [build|test|all] [build-dir]" >&2; exit 2 ;; esac
cuda=${NBODY_ENABLE_CUDA:-OFF}
[[ "$cuda" == ON || "$cuda" == OFF ]] || { echo 'NBODY_ENABLE_CUDA must be ON or OFF.' >&2; exit 2; }

if [[ "$action" != test ]]; then
    mpi_compiler=$(command -v "${MPICXX:-mpicxx}") || {
        echo 'Load matching C++, MPI, and CMake modules first or set MPICXX to the MPI wrapper.' >&2
        exit 2
    }
    options=(-DCMAKE_BUILD_TYPE=Release -DNBODY_ENABLE_MPI=ON -DNBODY_ENABLE_OPENMP=ON
             "-DNBODY_ENABLE_CUDA=$cuda" -DNBODY_BUILD_VIEWER=OFF -DBUILD_TESTING=ON
             "-DMPI_CXX_COMPILER=$mpi_compiler")
    if [[ "$cuda" == ON && -n ${NBODY_CUDA_ARCHITECTURES:-} ]]; then
        options+=("-DCMAKE_CUDA_ARCHITECTURES=$NBODY_CUDA_ARCHITECTURES")
    fi
    slots=${NBODY_TEST_SLOTS:-${SLURM_NTASKS:-}}
    if [[ -n "$slots" ]]; then
        [[ "$slots" =~ ^[1-9][0-9]*$ ]] || { echo 'NBODY_TEST_SLOTS must be positive.' >&2; exit 2; }
        options+=("-DMPIEXEC_MAX_NUMPROCS=$slots")
    fi
    cmake -S "$repo" -B "$build" "${options[@]}"
    cmake --build "$build" --config Release --parallel "${NBODY_BUILD_JOBS:-${SLURM_NTASKS:-2}}"
    compiler=$(sed -n 's/^CMAKE_CXX_COMPILER:[^=]*=//p' "$build/CMakeCache.txt")
    launcher=$(sed -n 's/^MPIEXEC_EXECUTABLE:[^=]*=//p' "$build/CMakeCache.txt")
    cuda_compiler=$(sed -n 's/^CMAKE_CUDA_COMPILER:[^=]*=//p' "$build/CMakeCache.txt")
    {
        date -u
        hostname
        if type module >/dev/null 2>&1; then module list; fi
        cmake --version
        printf 'C++ compiler=%s\nMPI wrapper=%s\nCTest MPI launcher=%s\n' "$compiler" "$mpi_compiler" "$launcher"
        "$compiler" --version
        if [[ "$cuda" == ON ]]; then
            "$cuda_compiler" --version
            sed -n '/^CMAKE_CUDA_ARCHITECTURES:/p' "$build/CMakeCache.txt"
        fi
        if [[ -x "$launcher" ]]; then "$launcher" --version || true; fi
        sha256sum "$build/nbody_sim"
        if git -C "$repo" rev-parse HEAD 2>/dev/null; then git -C "$repo" status --short; fi
    } > "$build/build-environment.txt" 2>&1
fi

if [[ "$action" != build ]]; then
    (
        cd -- "$build"
        tests=$(ctest -C Release -N)
        required_tests=(execution_workflow openmp_equivalence mpi_workflow_2)
        if [[ "$cuda" == ON ]]; then required_tests+=(cuda_workflow); fi
        for required in "${required_tests[@]}"; do
            if ! grep -Eq "Test +#[0-9]+: ${required}$" <<< "$tests"; then
                echo "Required Discovery test is missing: $required" >&2
                echo 'Check the configured backends, MPI launcher, and test slots.' >&2
                exit 2
            fi
        done
        ctest -C Release --parallel 1 --output-on-failure
    )
fi
