# NBodySim

**Direct N-body gravity across CPUs, clusters, and GPUs.** NBodySim is a C++17
graduate high-performance computing project for USC CSCI 596. It implements
five execution backends for a common simulation and measures where shared-memory,
distributed-memory, and GPU acceleration help. The standalone OpenGL viewer
plays the trajectories produced by any backend.

**[Comprehensive benchmark report](docs/benchmarks/README.md)** ?
[Build and run](#build-and-run) ? [Technical reference](docs/REFERENCE.md) ?
[Discovery workflow](docs/REFERENCE.md#deploy-and-benchmark-on-usc-discovery)

## Simulation demonstrations

<table>
  <tr>
    <td align="center"><b>Gravitational collapse and merging</b><br>
      <img src="docs/media/bang_collapse_merge.gif" alt="Gravitational collapse and merging" width="450"></td>
    <td align="center"><b>Galaxy collision</b><br>
      <img src="docs/media/galaxy_collide.gif" alt="Galaxy collision" width="450"></td>
  </tr>
  <tr>
    <td align="center"><b>Solar system formation</b><br>
      <img src="docs/media/solar_formation.gif" alt="Solar system formation" width="450"></td>
    <td align="center"><b>Stellar flyby</b><br>
      <img src="docs/media/stellar_flyby.gif" alt="Stellar flyby" width="450"></td>
  </tr>
</table>

The viewer renders shaded particles, trails, and a reference grid. It supports
orbit, pan, zoom, particle inspection, playback speed controls, and
interpolation between recorded frames. Use seeded initial-condition presets
or define scenarios with your own masses, positions, velocities, radii, and
fixed bodies. [Scenario and viewer reference](docs/REFERENCE.md#command-line-options)

## Simulation and parallel design

The simulator computes softened Newtonian gravity directly in double precision.
Each force evaluation costs O(N?). Velocity Verlet advances a half-step in
velocity, updates positions for a full step, recomputes accelerations, and
completes the velocity update. Fixed particles exert gravity and stay in place.
Optional contact processing handles elastic and inelastic collisions as well
as merges. Trajectories can be written as CSV or binary, with a configurable
recording interval and optional viewer settings.

| Backend | Force calculation and execution |
| --- | --- |
| **Serial** | Traverses the upper triangle of particle pairs and applies both contributions in one pass. |
| **OpenMP** | Distributes pair-loop rows across CPU threads, then reduces thread-private acceleration buffers. |
| **MPI** | Distributes contiguous pair ranges over ranks, then sums acceleration buffers with `MPI_Allreduce`. Ranks advance replicated state. Rank zero handles collisions and trajectory output. |
| **Hybrid** | Splits each rank?s pair range among OpenMP threads, reduces locally, then performs the MPI collective from the main thread. |
| **CUDA** | Assigns one GPU thread per particle. The CPU handles integration and collisions, and host and device buffers are reused across steps. |

[Force strategies, numerical limits, and benchmark metrics](docs/REFERENCE.md#parallel-force-strategy)

## Discovery benchmark results

The completed campaign on USC Discovery contains **286 jobs and 1,430 timed
runs**, with five repetitions per job. It covers **20 simulation scenarios and
50 matched baseline workloads** on AMD EPYC 7513 CPUs and an NVIDIA A100 PCIe
40 GB GPU. Baseline runs used one Serial core, four OpenMP threads, four MPI
ranks, two MPI ranks with two OpenMP threads each, or one GPU. Generated cases
used 100, 500, or 1,000 particles. Presets and custom cases retained their
original counts. The campaign also tested strong and weak scaling, fixed-core
node placement, collision modes, and trajectory output.

Each speedup compares a job median to the same workload?s Serial median.
Aggregate speedups use geometric means, with one baseline per backend and
workload. The scaling tests use their own layouts and are analyzed separately.

![Geometric mean speedup across matched workloads](docs/benchmarks/figures/overall_speedup.png)

**OpenMP led the tested baseline layouts.** With four threads, it achieved
**1.80?** geometric mean speedup and won **19 of 50** workloads. MPI followed
at **1.76?**, Hybrid at **1.68?**, and CUDA at **1.08?**. CUDA was fastest on
nine workloads.

![Execution and gravity speedup versus generated particle count](docs/benchmarks/figures/speedup_by_particles.png)

**CUDA?s advantage varied with size and workload.** Its geometric mean
execution speedup rose from **0.36?** at 100 generated particles to **2.25?**
at 1,000, where its measured gravity phase was **3.83?** faster. The
collision-free `bang_medium` case at 1,000 particles ran **8.04?** faster
end to end on the A100. In `bang_merge` at the same generated count, CUDA
reduced gravity time from **10.97 s to 4.15 s**, while CPU collision processing
stayed near **4.4 s**. The campaign timings do not isolate GPU kernel time
from the rest of the force phase.

**Scaling gains tapered as more nodes were added.** On the 1,000-particle
`bang_medium` strong-scaling case, 64 cores across 16 nodes yielded **12.27?**
for MPI and **9.00?** for Hybrid. At the same allocation size, work-normalized
weak-scaling efficiency reached **52.1%** and **39.8%**, respectively.
MPI communication was measurable and occupied a substantial part of those
runs. The timings do not isolate the effects of network latency, synchronization,
and other distributed overhead.

![Strong scaling and CPU parallel efficiency](docs/benchmarks/figures/strong_scaling_1.png)

**Binary reduced storage and writing time.** At the same 101-frame cadence,
binary occupied **38.4%** of the CSV size for the tested workload. Median
trajectory writing fell from **0.211 s to 0.010 s** for Serial and from
**0.292 s to 0.043 s** for CUDA. Median total runtime decreased by less than
3% in both CSV-to-binary comparisons.
Across all jobs, the median within-job interquartile range divided by median
runtime was **0.32%?0.80%**, depending on backend.

[Full report with per-workload charts, resource use, methods, and limits](docs/benchmarks/README.md)

## Build and run

Use CMake 3.16+ and a C++17 compiler for the CPU build. Build and run from
the repository root.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DNBODY_ENABLE_OPENMP=ON
cmake --build build --parallel
(cd build && ctest --output-on-failure)
./build/nbody_sim --mode random --particles 100 --steps 100 --seed 42 --backend openmp --threads 4
```

Use `--config simulations.txt` to run the supplied batch. Omit `--backend`
for Serial. For MPI or Hybrid, configure with `-DNBODY_ENABLE_MPI=ON` and
use a matching launcher. For CUDA, use CMake 3.18+, a compatible toolkit,
`-DNBODY_ENABLE_CUDA=ON`, and a `CMAKE_CUDA_ARCHITECTURES` value for your GPU.
On Windows with Visual Studio, use `--config Release` for the build and
`-C Release` for CTest. [Platform-specific build instructions](docs/REFERENCE.md#build-and-test)

To visualize a run, enable `-DNBODY_BUILD_VIEWER=ON` with GLFW 3.4 and GLAD 1
available, then pass the output directory or trajectory file to the viewer.

```bash
./build/visualization/nbody_viewer output
```

On Windows, the Visual Studio viewer is
`build/visualization/Release/nbody_viewer.exe`.
[Viewer prerequisites, controls, and trajectory formats](docs/REFERENCE.md#opengl-trajectory-viewer)

## Reproduce the analysis

With the campaign?s `summary.csv`, `measurements.csv`, and `manifest.json`
in the repository root:

```bash
python -m pip install matplotlib
python scripts/discovery/benchmark_plots.py . --all
```

[Campaign planning, Slurm submission, and data retrieval](docs/REFERENCE.md#automated-benchmark-campaigns)
