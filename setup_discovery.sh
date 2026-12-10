#!/bin/bash
# Run with: source ~/setup_discovery.sh
cd "$HOME/finalProject/NBodySim" || return 1
module load gcc/13.3.0 || return 1
module load openmpi/5.0.5 || return 1
module load cmake/3.29.4 || return 1
module load cuda/12.6.3 || return 1
export NBODY_MPI_PLUGIN=pmix_v5
export NBODY_RESULTS_DIR="$PWD/build/discovery-results"
export CXX="$(command -v g++)"
export CUDAHOSTCXX="$CXX"
export NBODY_CUDA_ARCHITECTURES=80
export NBODY_GPU_TYPE=a100
mkdir -p build || return 1
module list
printf '\nNBodySim environment ready.\n'
