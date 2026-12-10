# NBodySim

NBodySim is a C++ N-body gravitational simulation project for USC CSCI 596.
The simulator runs serially by default and supports optional OpenMP, MPI, Hybrid (MPI + OpenMP), and CUDA backends.
It writes trajectories for playback in the standalone 3D OpenGL viewer.

## Simulation Demonstrations

<table>
  <tr>
    <td align="center">
      <b>Gravitational Collapse and Merging</b><br>
      <img src="docs/media/bang_collapse_merge.gif" width="450">
    </td>
    <td align="center">
      <b>Galaxy Collision</b><br>
      <img src="docs/media/galaxy_collide.gif" width="450">
    </td>
  </tr>
  <tr>
    <td align="center">
      <b>Solar System Formation</b><br>
      <img src="docs/media/solar_formation.gif" width="450">
    </td>
    <td align="center">
      <b>Stellar Flyby</b><br>
      <img src="docs/media/stellar_flyby.gif" width="450">
    </td>
  </tr>
</table>

## Project layout

| Path | Purpose |
| --- | --- |
| `src/` | Physics, integration, configuration, trajectory I/O, and conversion |
| `include/` | Particle representation and module interfaces |
| `visualization/` | Standalone OpenGL trajectory viewer |
| `tests/` | Automated physics and integration tests |
| `benchmarks/` | Discovery benchmark configurations |
| `scripts/discovery/` | Headless build, test, and Slurm job workflows |
| `simulations.txt` | Batch scenarios, including the preset demos and stress test |
| `build/` | Generated CMake build tree on Windows and Linux |
| `output/` | Default location for generated trajectories |
| `saved_sim/` | Local archive for simulation results you keep manually |

## Build and test

Use CMake 3.16 or newer and a C++17 compiler. Run these commands from the project
root. Both workflows use `build/`.

### Windows with Visual Studio

Use Developer PowerShell with the **Desktop development with C++** workload.
The build below includes the simulator, tests, and 3D viewer.

```powershell
cmake -S . -B build -DNBODY_BUILD_VIEWER=ON -DNBODY_ENABLE_OPENMP=ON
cmake --build build --config Release
Push-Location build
ctest -C Release --output-on-failure
Pop-Location

.\build\Release\nbody_sim.exe --mode solar-system --dt 0.005 --steps 1000 --output-dir output/solar_example
.\build\visualization\Release\nbody_viewer.exe .\output\solar_example
```

### Linux or Discovery command-line build

Use GCC or Clang with Make or Ninja. On Discovery, load the available compiler and
CMake modules. For an OpenMP build, select a compiler with its OpenMP runtime
(for example, GCC with libgomp or Clang with libomp).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DNBODY_BUILD_VIEWER=OFF -DNBODY_ENABLE_OPENMP=ON
cmake --build build
(cd build && ctest --output-on-failure)
./build/nbody_sim --mode random --particles 100 --steps 1000 --seed 42 --output-dir output/random
```

Both parallel build options default to `OFF`. An executable built with either
option still uses the original serial kernel when the backend is omitted or
set to `serial`.

### MPI on Linux, Discovery, or WSL

Use a matching MPI compiler environment and process launcher. On Ubuntu or
Ubuntu WSL, install `openmpi-bin` and `libopenmpi-dev` for Open MPI. Build and
launch the Linux executable inside WSL. On Discovery, load the compiler,
MPI, and CMake modules for the same toolchain and launch within your allocation.

```sh
cmake -S . -B build/mpi -DCMAKE_BUILD_TYPE=Release -DNBODY_ENABLE_MPI=ON -DNBODY_ENABLE_OPENMP=ON
cmake --build build/mpi --parallel
(cd build/mpi && ctest --output-on-failure)
mpirun -np 4 ./build/mpi/nbody_sim --config simulations.txt --backend mpi
mpirun -np 4 ./build/mpi/nbody_sim --config simulations.txt --backend hybrid --threads 8
```

Hybrid execution requires both `NBODY_ENABLE_MPI=ON` and `NBODY_ENABLE_OPENMP=ON`.
Pure MPI builds can leave OpenMP off. Use a separate build directory for the
Windows executable. For native Windows MPI, install the matching Microsoft
MPI SDK and runtime and configure with `-DNBODY_ENABLE_MPI=ON`. Use
`mpiexec -n 4` with the native executable. The MPI validation in this project
was run on Open MPI in Ubuntu WSL. The tests register 1, 2, 4, and 8 ranks as
allowed by CMake's detected `MPIEXEC_MAX_NUMPROCS`. With both dependencies
enabled they also test hybrid execution with several rank and thread counts.

The four-rank hybrid command requests eight threads **per rank**. Allocate
32 CPU cores for that configuration. With Open MPI, use
`--map-by slot:PE=8 --bind-to core` to give each rank eight cores, and
`OMP_PLACES=cores OMP_PROC_BIND=close` to bind the OpenMP workers within its
allocation. Adapt the placement flags to the launcher provided on your system.

### CUDA build and tests

CUDA is an optional, single-GPU force backend. In blocks of 128 threads, each thread computes the
acceleration of one particle by summing its direct, softened gravitational
interactions in double precision. This is still O(N²). A movable pair is
evaluated in both directions so each thread can write its own result. Fixed
particles exert gravity and keep zero acceleration. The CPU advances the
particles, resolves collisions and merges, and writes trajectories.

Each force call uploads positions, masses, and fixed flags and downloads
accelerations. Host and GPU buffers are reused across steps and retain
their capacity after a merge. CUDA runs in one process with one host thread.
Use `--threads` only with OpenMP or Hybrid.

Install the NVIDIA CUDA Toolkit and a compatible driver and host compiler.
CUDA builds require CMake 3.18 or newer. On WSL, install the Linux toolkit
and use the GPU driver provided by Windows. On native Windows, use the
Visual Studio toolset supported by your toolkit. For example, CUDA 12.6
supports Visual Studio 2022, so configure with `-G "Visual Studio 17 2022" -A x64`
and add `--config Release` to the build and `-C Release` to CTest. The Windows
executable is in `build/cuda/Release`.
[NVIDIA WSL guide](https://docs.nvidia.com/cuda/wsl-user-guide/index.html) ·
[NVIDIA CUDA 12.6 Windows guide](https://docs.nvidia.com/cuda/archive/12.6.3/cuda-installation-guide-microsoft-windows/index.html)

```bash
# Example for an NVIDIA GPU with compute capability 8.6. Set this for your GPU.
cmake -S . -B build/cuda -DCMAKE_BUILD_TYPE=Release \
  -DNBODY_ENABLE_CUDA=ON -DCMAKE_CUDA_ARCHITECTURES=86 -DNBODY_BUILD_VIEWER=OFF
cmake --build build/cuda --parallel
ctest --test-dir build/cuda --output-on-failure
./build/cuda/nbody_sim --backend cuda --config scripts/discovery/smoke.ini --metrics
```

Use a fresh build directory when changing compilers. Set `CUDACXX` before
configuration if `nvcc` is outside `PATH`. Enable OpenMP or MPI independently
with their existing CMake options. CTest's `cuda_workflow` compares Serial
and CUDA trajectories with and without collisions, including merges and
the case of one surviving particle. It requires a visible GPU. Use
`ctest --test-dir build/cuda -L cuda --output-on-failure` to rerun it or
`-LE cuda` to run the CPU suite on a node without a GPU.

## Execution and benchmarking

Execution options work with either a batch file or a single-run CLI command.
Set simulation parameters inside the batch file when passing `--config`.
Existing batch files work as written.

| Option | Meaning |
| --- | --- |
| `--backend serial\|openmp\|mpi\|hybrid\|cuda` | Choose the force backend. The default is `serial`. |
| `--threads N` | Request a positive thread count per process for OpenMP or hybrid execution. Omit it to use the OpenMP runtime default, which can be set with `OMP_NUM_THREADS`. |
| `--metrics` | Print detailed per-run phase timings, counters, and process memory. |
| `--benchmark` | Enable detailed metrics and suppress terminal progress redraws. |
| `--no-trajectory` | Run every calculation without writing trajectory files or sidecars. Batch cleanup is skipped, so previous playback files are preserved. |
| `--benchmark-csv PATH` | Enable benchmark mode and append one record per completed simulation. Use a separate file from trajectory output. |

```sh
nbody_sim --config simulations.txt
nbody_sim --config simulations.txt --backend serial
nbody_sim --config simulations.txt --backend openmp --threads 8
nbody_sim --config simulations.txt --backend serial --benchmark --no-trajectory --benchmark-csv benchmarks/results-v3.csv
nbody_sim --config simulations.txt --backend openmp --threads 8 --benchmark --no-trajectory --benchmark-csv benchmarks/results-v3.csv
mpirun -np 4 ./build/mpi/nbody_sim --config simulations.txt --backend mpi --benchmark --no-trajectory --benchmark-csv benchmarks/results-v3.csv
mpirun -np 2 ./build/mpi/nbody_sim --config simulations.txt --backend hybrid --threads 4 --benchmark --no-trajectory --benchmark-csv benchmarks/results-v3.csv
```

On Windows PowerShell, use `.\build\Release\nbody_sim.exe` in place of
`nbody_sim`. On Linux, use `./build/nbody_sim`. Use the same batch file, output
policy, build type, and machine for comparisons. The CSV records the effective
particle, seed, timestep, collision, spawn, and output settings, including
ordered manual particle definitions. Keep the original configuration and note
the compiler, hardware, and OpenMP environment alongside results when comparing
machines or builds.

- **Initialization** measures initial-condition generation and setup before the
  first force call. **Gravity** includes the initial force call, each subsequent
  force call, and OpenMP scratch setup and reduction. **Integration** covers
  the two velocity/position update phases. **Collision processing** measures the
  sequential overlap and resolution phase when enabled.
- **Simulation time** includes initialization and calculations. **File-writing
  time** includes creating trajectory files, formatting and writing frames, and
  writing the view sidecar. **Execution time** is elapsed wall time for the run,
  including trajectory output if enabled. Console summaries and benchmark
  CSV export occur afterward. Batch elapsed time also includes batch setup.
- **Force calls** are one initial evaluation plus one per integration step.
  **Pair evaluations** sum `N × (N − 1) / 2` over those calls using the live
  particle count at each call. **Interactions per second** divides that sum by
  measured gravity time. The force kernel has no counter updates in its pair loop.
- **Collision checks** count actual overlap tests, excluding fixed–fixed pairs
  and including repeated passes. Resolved collisions, merges, and initial and
  final particle counts are reported separately.
- **Actual threads** is the largest team observed in a run. Small systems and
  shrinking particle counts can use fewer workers than requested, and the
  OpenMP runtime may limit team size. **Peak process memory** is the process
  high-water working set on Windows or resident set on Linux. Batch runs share
  a process, so a later run may report a peak reached during an earlier run.

For CUDA, gravity time includes staging data, transfers, and the completed
kernel. The CSV uses the same schema, including `gravity_s`, `simulation_s`,
`file_writing_s`, and `execution_s`. Pair counters and interactions per second
use the same logical unordered pair count for all backends. Actual threads
and total workers describe host execution. Peak process memory excludes GPU
memory.

For a Serial-to-CUDA speedup comparison, run the same Release binary and
configuration on the same machine, with matching output settings.

```bash
for backend in serial cuda; do
  ./build/cuda/nbody_sim --backend "$backend" --config benchmarks/discovery.ini \
    --no-trajectory --benchmark-csv build/cuda-comparison-v3.csv
done
```

Repeat the runs and divide median Serial `execution_s` by median CUDA
`execution_s` for end-to-end speedup. Use `gravity_s` for force-phase speedup.
Omit `--no-trajectory` for both backends to measure trajectory writing too,
and use a separate CSV for that comparison. In batch mode each trajectory
run replaces previous generated output.

With `--metrics` or benchmark mode, MPI and hybrid add the process count, collective
calls, logical communication bytes, and rank-level pair counts, calculation
times, and peak memory. Min, max, and mean describe the distribution across
ranks. The global pair count is the sum of the rank pair counts. Force calls
and collisions are counted once for the simulation. The MPI backend uses one
thread per rank.

- **Communication time** is the largest rank total spent in blocking data
  collectives, including any wait inside those calls. **Synchronization time**
  is the largest wait at the end-of-run barrier. These times can overlap
  reported phase times across ranks.
- **Collective calls** count each in-run collective once, including the end
  barrier. Logical bytes count the broadcast payload once per recipient and
  one input acceleration buffer per rank for an all-reduce. This measures the
  application's data volume. MPI's network traffic depends on its algorithm
  and transport. Config distribution, the startup barrier, and the final
  metrics gathers are outside these counters.
- **Execution time** is rank zero's elapsed wall time through the end barrier
  and any trajectory writes. **Simulation time** reports rank zero's
  calculation time, including its force collectives. Rank calculation times
  can include waiting for other ranks, including periods when rank zero is
  writing output. Launcher startup and `MPI_Init` fall outside the run timings.

Thread metrics include the requested team size if supplied, the peak observed
team size on each rank, and pair counts by thread index. Total workers sums the
rank-level peak team sizes. With dynamic teams or changing particle counts,
those peaks can occur at different steps. Thread reduction time covers the
local acceleration-buffer reduction through the OpenMP team join. The summary
reports the largest accumulated reduction time across ranks, and the timer
adds no measurement-only barrier. Both the local reduction and communication
are included in the gravity phase.

Benchmark CSVs now use **schema version 3**. It appends worker totals, rank
team sizes, thread reduction times, and thread-level pair counts to the
version 2 columns. Rank lists use `|`, and counts within a rank use `:`.
A rank memory value of zero means the metric was unavailable. Use a new
filename for v3. Attempted appends to v1 or v2 fail and preserve the existing
logs.

### Parallel force strategy

The original serial kernel remains the baseline. OpenMP assigns the longer
and shorter rows of the triangular pair loop cyclically to workers. Each
unordered pair is evaluated once, and each worker accumulates both contributions
in its own acceleration buffer. A barrier precedes the reduction, which sums
worker contributions in thread order for each particle. Scratch storage is
reused and scales as O(threads × particles). Independent integration updates
also use OpenMP at 4,096 particles or more. Collision detection and resolution
stay sequential.

Thread startup, reduction, and memory traffic can outweigh the gains for small
systems. Floating-point addition order changes with the number of workers, so
parallel results are checked within tolerance. Over long chaotic runs, or near a
collision threshold, even small rounding differences can change later outcomes.
MPI divides the flattened upper triangle into contiguous ranges. Each rank
evaluates either the floor or ceiling of the global pair count divided by
the number of ranks, so a range can begin or end inside a triangular row.
Each rank accumulates both contributions for its assigned pairs. One
`MPI_Allreduce` sums the acceleration buffers for every force call with
nonzero pair work. A one-rank MPI run uses the serial force kernel.

Rank zero reads the batch file and broadcasts its contents. It generates the
initial particle state and distributes positions, velocities, radii, masses,
IDs, fixed flags, and colors. Each rank advances its replicated state with the
same Velocity Verlet updates. When collisions are enabled, rank zero checks
contacts and broadcasts a small change header each step. Resolved contacts
trigger a state broadcast, including any changes to the particle count and IDs.
Rank zero handles trajectory files, cleanup, console output, and benchmark
export. Fatal errors abort the MPI job so peers can leave pending collectives.

Hybrid execution subdivides each MPI rank's contiguous pair range among the
actual OpenMP team. Threads on a rank receive pair counts that differ by at
most one per force call. Each thread accumulates both contributions in its
private buffer. The team reduces those buffers in thread order into one
acceleration buffer and joins before the main thread calls `MPI_Allreduce`.
This follows `MPI_THREAD_FUNNELED`. It also allows ranks with little work to
use smaller teams while keeping the same MPI collectives. Rank-zero collision
processing and particle broadcasts are shared with pure MPI.

MPI replicates O(N) particle state on every rank. Hybrid adds
O(threads × particles) scratch per rank. All-reduce traffic, thread reduction,
and sequential collisions can limit scaling. Parallel summation can introduce
roundoff differences across team sizes and backends.

In a Windows Release test on an AMD Ryzen 9 9950X, 4,000 random particles
with seed 42 and 120 steps took a median of 3.003 s for gravity in serial and
0.459 s with eight OpenMP threads (6.55× speedup over three runs each).
Trajectory output and collisions were disabled. Both backends performed
121 force calls and 967,758,000 pair evaluations per run. Use the same
`--mode random --particles 4000 --seed 42 --steps 120 --no-trajectory`
arguments with the benchmark options above to repeat the comparison.

### Preliminary MPI benchmark

Ubuntu WSL, GCC Release, Open MPI 4.1.6, and AMD Ryzen 9 9950X. All backends
used the same executable, 4,000 random particles, seed 42, and 120 steps,
with collisions and trajectory output disabled. Each row is the median of
three runs. OpenMP used `OMP_PLACES=cores` and `OMP_PROC_BIND=close`. MPI
used `--bind-to core --map-by core`.

| Backend | Workers | Gravity (s) | Execution (s) | MPI communication (s) | Execution speedup |
| --- | ---: | ---: | ---: | ---: | ---: |
| Serial | 1 | 2.782 | 2.783 | 0 | 1.00× |
| OpenMP | 8 threads | 0.565 | 0.569 | 0 | 4.90× |
| MPI | 1 rank | 2.778 | 2.780 | 0 | 1.00× |
| MPI | 2 ranks | 1.688 | 1.690 | 0.017 | 1.65× |
| MPI | 4 ranks | 0.905 | 0.906 | 0.020 | 3.07× |
| MPI | 8 ranks | 0.502 | 0.504 | 0.044 | 5.52× |

Each run evaluated 967,758,000 pairs. This is a single-machine compute
benchmark. Multi-node communication and collision-heavy runs have different
scaling costs.

### Affinity-controlled hybrid benchmark

Ubuntu WSL, GCC 13.3 Release, Open MPI 4.1.6, and AMD Ryzen 9 9950X. All
layouts ran the same build with 4,000 random particles, 120 steps, seed 42,
collisions disabled, and trajectory output disabled. The table uses five
trials per layout. Serial used CPU 0. Every parallel layout used the same
eight WSL-reported cores (CPU IDs 0, 2, 4, 6, 8, 10, 12, and 14), with
disjoint CPU masks per rank and OpenMP workers bound inside each mask.

| Backend | Ranks × threads | Median execution (s) | Speedup | Parallel efficiency | MPI communication (s) | Share of execution |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Serial | 1 × 1 | 2.719 | 1.00× | 100.0% | 0 | 0% |
| OpenMP | 1 × 8 | 0.421 | 6.46× | 80.7% | 0 | 0% |
| MPI | 8 × 1 | 0.431 | 6.30× | 78.8% | 0.036 | 8.4% |
| Hybrid | 2 × 4 | 0.512 | 5.30× | 66.3% | 0.035 | 6.8% |
| Hybrid | 4 × 2 | 0.517 | 5.26× | 65.8% | 0.100 | 19.3% |

Speedup uses median serial execution time divided by the layout's median
execution time. Efficiency divides speedup by total workers. Communication
share divides the median of the largest rank communication times by median
execution time. It includes waiting inside collectives and excludes launcher
startup. All 25 runs reported exactly 967,758,000 pairs. OpenMP had the shortest
execution time in this single-node test.

## Command-line options

| Option | Default | Meaning |
| --- | --- | --- |
| `--mode` | `two-body` | Select any of the six initial-condition presets below. |
| `--particles` | Depends on mode | Total count, including any central body. |
| `--dt` | `0.001` | Positive time step in simulation units. |
| `--steps` | `1000` | Number of integration steps. Use 0 to export the initial state alone. |
| `--seed` | `42` | Unsigned 32-bit seed for random, solar-system, galaxy, and collision modes. |
| `--spawn-radius` | | Positive radius for spherical spawning in random mode. |
| `--spawn-center` | `0,0,0` | Comma-separated XYZ center for random spawning. |
| `--spatial-scale` | `1` | Positive length scale for all initial conditions and gravitational softening. |
| `--output-dir` | `output` | Destination directory, created if needed. |
| `--output-format` | `both` | Write `csv`, `binary`, or `both`. |
| `--output-interval` | `10` | Write every Nth integration step. N must be a positive integer. |
| `--help` | | Print usage. |
| `--progress true\|false` | `true` | Show the progress bar and ETA. Use `--progress false` for benchmarking. |

By default, each run writes `trajectory.bin` and `trajectory.csv`. Use
`output_format` and `output_interval` in a `[simulation]` section to set these per run.
For example, `output_format = binary` and `output_interval = 10` record steps
0, 10, 20, and 25 in a 25-step run. The initial and final states are always
recorded. For the original per-step CSV output, use `output_format = csv`
and `output_interval = 1`. Output settings affect only recording. Integration
and collision detection still run at every calculation step.

CSV uses columns `step,time,particle_id,x,y,z,radius`.
Runs with manual particles or a generated-particle color append
`red,green,blue` as integers from 0 to 255.
Particles without an assigned color have three empty color fields. The viewer
uses the assigned colors for spheres and trails and its ID-based palette for
particles without an assigned color.
Frames start at step 0 and time 0. Each contains one row per live body in
ascending ID order. Initial IDs start at zero. Generated particles come first,
followed by manual particles in declaration order. When two movable particles
merge, both original IDs retire and the new body gets a fresh ID. It inherits
an assigned color if either particle has one, using the lower original ID if
both have assigned colors.
A fixed body keeps its ID and color when it absorbs another body.
Reusing an output directory overwrites the selected format files.

Binary trajectories use a versioned header, fixed-width little-endian integers,
IEEE-754 binary64 timestamps, positions, and radii, and optional RGB per body.
Each frame stores its original step and current particle count. A completion
marker allows readers to reject interrupted writes. Windows and Linux use the
same wire format.

### Initial-condition presets

All presets use the same dimensionless distance, mass, and time units, with
`G = 1` and Plummer softening length `0.01`. Their positions and velocities
have three components. The original two-body case intentionally remains in XY.

| Mode | Particle count | Initial conditions |
| --- | --- | --- |
| `two-body` | Exactly 2 (default 2) | Two unit masses separated by one unit, with equal and opposite circular velocities from the softened force. |
| `random` | At least 1 (default 100) | Seeded uniform positions in the cube [−1, 1]³, small random velocities, and equal masses totaling one. |
| `solar-system` | At least 2 (default 9) | Central mass 1 and orbiters totaling 0.003, on nearly circular orbits with seeded phases and small inclinations. Radii are spaced from 0.35 toward 2. This is an idealized system. |
| `galaxy` | At least 2 (default 100) | Central mass 3 with a disk of mass 0.3. Disk radii are sampled uniformly by area from 0.4 to 3, with seeded phases and inclinations. |
| `collision` | At least 2 (default 100) | Two seeded spherical clusters, each of mass 1 and radius 0.65, approach at an initial relative speed of roughly 1.1 with a 0.5 transverse offset. |
| `three-body` | Exactly 3 (default 3) | Three unit masses with fixed perturbed figure-eight starting positions and velocities, producing a complex encounter with nonzero Z motion. |

The disk presets estimate starting speeds from the softened field of the central
mass. Every particle then evolves under the full solver. The disk and collision
presets start in their center-of-mass frame. The galaxy and clusters are
demonstration initial conditions with no equilibrium or long-term stability guarantee.

### Radii and contact physics

Set these keys in `[simulation]`. They also have single-run CLI equivalents
with hyphens in place of underscores.

| Setting | Default | Meaning |
| --- | --- | --- |
| `collisions` | `false` | Enable sphere contact handling with `true`. |
| `collision_type` | `elastic` | Select `elastic`, `inelastic`, or `merge`. |
| `restitution` | `0.5` | Normal restitution from 0 to 1, used for inelastic impacts. |
| `min_radius` / `max_radius` | `0.02` / `0.02` | Bounds for ordinary body radii in simulation distance units. |
| `central_radius` | `0.07` | Radius of the central body in solar-system and galaxy modes. |

Radii must be from `1e-9` to `1e6`, with `min_radius <= max_radius`. Unequal bounds
produce seeded uniform radii. Masses scale with the cube of radius within each
group while preserving the preset's total mass, including each cluster's mass
in collision mode. The central body's mass stays constant during preset initialization. Two-body and three-body use
the midpoint radius for each body and keep their original masses and velocities.
Equal bounds keep the original preset masses in every mode. The `collision`
preset describes how the clusters start. Use `collisions = true` to enable contact.

The solver checks overlaps after the Verlet drift and before recomputing
gravity. Between movable particles, elastic and inelastic contacts conserve linear momentum and leave
tangential velocities alone. Elastic impacts conserve kinetic energy at the
instant of impact. Inelastic impacts reduce the normal relative speed by the
restitution factor. Merges between movable particles conserve mass, linear momentum, and sphere volume and
place the new body at the center of mass. Bodies carry no spin or friction.

Contact detection is discrete. Fast bodies can pass through each other between
steps, and up to four passes per step may leave residual overlap in dense
systems. Choose a time step small enough to resolve encounters. Overlap
correction can change gravitational potential energy.

### Spawn region and spatial scale

For `mode = random`, set `spawn_radius` to sample generated particle centers
uniformly throughout a sphere. Set `spawn_center` to three comma-separated
coordinates. With a center alone, the usual cube is translated to that center.
Omitting both settings preserves the preset's existing seeded cube behavior.
The spawn region applies to generated particles, including retries around
manual bodies.

In a random-mode `[simulation]` section, `velocity_mode = random` is the
default and keeps the preset's seeded random velocities. With
`velocity_mode = radial`, each generated particle starts with an outward
velocity equal to its displacement from `spawn_center` (the origin by default)
times `expansion_rate`. The rate defaults to 1 in radial mode and 0 in random
velocity mode. In random velocity mode, an explicit rate adds the same outward
component to the preset velocities.

`velocity_noise` adds a vector of the specified magnitude in a seeded,
uniformly random direction for each generated particle. It defaults to 0.
Both numeric settings must be finite and nonnegative. These settings apply
only to generated particles. The resulting velocities are multiplied by
`spatial_scale` along with the initial positions.

Set `random_color = 70, 160, 255` in `[simulation]` to use one RGB color for
generated particles and their trails in the `random`, `galaxy`,
`solar-system`, and `collision` modes. Each channel must be an integer from
0 to 255. Manual particles keep their own `color` settings. Omit
`random_color` to use the viewer's automatic palette for generated particles.

Set `spatial_scale` in any mode. A factor `S` multiplies the spawn center and
extent, all initial positions, physical radii, velocities, and gravitational
softening by `S`, and multiplies all masses by `S³`. This preserves the
gravitational motion up to the change in spatial units and numerical rounding,
with the same time step and simulated duration. CSV positions and radii are
written in the scaled units. The default `1` preserves the original units.

```ini
[simulation]
name = spherical_cloud
mode = random
particles = 24
spawn_radius = 1.5
spawn_center = 0.3, -0.2, 0.1
velocity_mode = radial
expansion_rate = 0.25
velocity_noise = 0.02
random_color = 70, 160, 255
spatial_scale = 10
steps = 1000

[visualization]
camera_fit = initial
min_sphere_pixels = 4
```

### Manually defined particles

Add `[particle]` sections after the batch `[simulation]` settings and before
its optional `[visualization]` section. In preset modes, `particles` counts only
generated bodies, including any preset central body. Manual bodies add to that
count. Use `mode = custom` for a manual-only run and omit `particles`.
Each manual particle requires all seven
fields. Names are unique and case-sensitive within a run. Mass must be finite
and positive, and radius must be between `1e-9` and `1e6` in simulation distance
units. Position and velocity each take three finite, comma-separated numbers.
Color takes three comma-separated integers from 0 to 255. Preset radius and
seed settings apply to generated bodies.

All bodies share the same gravity solver and collision settings. Initial
placement keeps generated spheres clear of manual spheres, even with collisions
disabled. In `random` mode, overlapping generated positions are resampled from
the configured spawn region using the configured seed. If placement fails after 1,024
retries for a particle, the batch stops before cleaning up previous results.
Other presets shift the generated group along positive X when needed, preserving
its internal layout and velocities. Manual positions stay as configured.
The batch file includes mixed random and galaxy examples.

```ini
[simulation]
name = custom_orbit
mode = custom
dt = 0.005
duration = 7
collisions = false

[particle]
name = Anchor
mass = 1
radius = 0.12
position = 0, 0, 0
velocity = 0, 0, 0
color = 255, 186, 68
fixed = true

[particle]
name = Orbiter
mass = 0.005
radius = 0.045
position = 1, 0, 0
velocity = 0, 1, 0
color = 70, 174, 255
fixed = false
```

A fixed particle stays at its configured position with zero velocity even if
its input velocity is nonzero. It still exerts gravity on movable particles.
With `collisions = false` all overlap handling is disabled. With
`collisions = true`, contacts involving fixed particles follow these rules:

| Contact | Result |
| --- | --- |
| Elastic | The movable body takes the full overlap correction and its normal velocity reverses. |
| Inelastic | The movable body takes the full overlap correction and rebounds with its normal speed scaled by `restitution`. Tangential velocity stays the same in both bounce modes. |
| Merge | The fixed body absorbs the movable body's mass and sphere volume. Its position, zero velocity, ID, and color are preserved. The absorbed ID retires. |
| Two fixed bodies | The solver ignores the contact in every mode. |

The fixed position is an external constraint. Total momentum and energy
conservation may not apply to the movable-particle system, particularly
when contacts transfer momentum to that constraint or remove a movable body.
The batch file includes an orbit with contact disabled and an impact demo
with merging enabled.

## Batch simulations

Use the included `simulations.txt` from the project root:

```powershell
.\build\Release\nbody_sim.exe --config simulations.txt
```

On Linux, run `./build/nbody_sim --config simulations.txt`. Batch mode accepts
execution and benchmark flags alongside `--config`. Put simulation settings
in the batch file. The existing single-run flags remain available.

### Run and view the batch on Windows

Build the Release simulator and 3D viewer using the Windows commands above.
Then, from PowerShell in the project root, run:

```powershell
.\run_all.ps1
.\run_all.ps1 -ViewOnly
```

The first command runs the full batch before opening its trajectories. Use
`-ViewOnly` to replay existing CSVs without running the simulator or cleaning up output. The script
follows the order in `simulations.txt`, shows the current name and how many
entries remain, and waits for each viewer window to close. Missing CSVs are
reported and skipped.

If your local PowerShell session blocks scripts, you can run this local script
in a separate process with `powershell.exe -ExecutionPolicy RemoteSigned -File .\run_all.ps1 -ViewOnly`.
Omit `-ViewOnly` to run the batch first.

Repeat the `[simulation]` section for each run. Use one `key = value` per line.
Blank lines are allowed, and `#` and `;` start comments anywhere on a line.
Each section requires a unique `name` and exactly one of `steps` or `duration`.
Names use ASCII letters, digits, underscores, or hyphens. Name uniqueness is
case-insensitive, and Windows device names such as `CON` are rejected.
The optional `mode`, `particles`, `dt`, and `seed` settings have the same defaults
and validation as their single-run flags.

`duration` is a finite, nonnegative amount of simulated time. The simulator
rounds `duration / dt` up to a whole step so the final time reaches or exceeds
the requested duration. A ratio within floating-point roundoff of a positive
integer uses that integer. For example, `duration = 0.14` with `dt = 0.125`
uses two steps and ends at time 0.25. A zero duration writes only the initial frame.

The entire configuration is validated before cleanup. A valid batch removes
previous `trajectory.csv`, `trajectory.bin`, and `trajectory.view.ini` files from `output/` and its
immediate run folders, including runs omitted from the new configuration. It
also removes run folders emptied by cleanup. These paths are relative to the
working directory. Cleanup preserves unrelated files and skips links and
junctions. Single-run CLI invocations bypass batch cleanup.
Before removing any result, the simulator checks all candidates for Windows
delete-sharing restrictions or Unix advisory `flock` locks. If a result is
locked, the batch reports its path and leaves the previous results in place.

Move any run you want to keep into `saved_sim/` before starting another batch.
The simulator creates that directory if needed and leaves its contents untouched.
Git ignores the archive.

Simulations run sequentially in file order. Each writes the selected trajectory
formats under `output/<name>/` and reports its particle count, output paths,
simulation time, and file-writing time. If a run fails, the batch stops and
results already written by that batch remain.

Each run prints its batch position, name, particle count, time step, total
steps, simulated duration, and collision settings. The terminal progress line
updates in place at most five times per second during steady execution. It
adapts to the terminal width and shows the percentage, completed steps,
elapsed time, and estimated time remaining. Redirected output gets one
completion line per run. Add `progress = false` to a `[simulation]` section to
disable its progress line while keeping the start and final statistics.

The final statistics include the live particle count, resolved collisions,
merges, calculation time, file-writing time, and elapsed execution time. A
collision is a contact resolved by the solver, including merges. A pair can
contribute more than once if the solver corrects it in multiple passes.
Calculation and file-writing timers exclude progress display. The batch
summary totals these counters and reports elapsed time for the entire batch.

An optional `[visualization]` section after the simulation settings and any manual particles
applies to that simulation only. Omitted keys use viewer defaults:

```ini
[simulation]
name = orbit_demo
mode = solar-system
dt = 0.005
duration = 5
seed = 42

[visualization]
particle_size = 9
trails = true
trail_length = 80
sphere_quality = 12
trail_width = 2
camera_fit = full
min_sphere_pixels = 3
```

`particle_size` is an integer from 1 to 64 (default 8). It scales the drawn
radius by `particle_size / 8`. `trails` is `true` or `false` (default false),
`trail_length` is 1 to 256 simulation step intervals (default 32),
`trail_width` is 1 to 12 pixels (default 2), and `sphere_quality` is 4 to 32
latitude subdivisions (default 10). `camera_fit = full` (default) frames the
entire trajectory, and `camera_fit = initial` frames only the first snapshot.
With initial fitting, bodies dispersing later may move outside the view.
`min_sphere_pixels` sets a nominal minimum rendered sphere diameter in
framebuffer pixels (an integer from 0 to 256, default 0 to disable).
It changes rendering and picking only. Batch mode saves these settings in
`trajectory.view.ini` beside the trajectory files. The viewer automatically loads the sidecar
if present. A new run in the same directory without view settings clears the
generated sidecar. View options never enter the gravitational solver.

## Design and limits

- The force kernel evaluates each unordered pair once and applies equal and opposite forces to movable pairs. A fixed body contributes to the field while its acceleration stays zero. Velocity Verlet uses a half velocity update, a full position update, a force recalculation, and a second half velocity update. The force kernel and integrator have no dependency on command-line parsing, CSV, or visualization.
- The executable reports wall-clock simulation time for initialization and integration, and file-writing time for directory creation, formatting, writes, and close. The two times are measured separately with `std::chrono::steady_clock`.
- The solver costs O(N²) per step, and output scales with the number of recorded particle states. Softening bounds close-range acceleration for the provided masses, but the fixed time step still needs to be small enough to resolve encounters. Large steps can produce inaccurate trajectories.
- CTest covers softened gravity, orbits, collision conservation and restitution, overlap resolution, seeded radii, batch configuration, and reading old and new trajectories.

## OpenGL trajectory viewer

The optional 3D viewer uses GLFW 3.4 for window and input handling and GLAD 1 to
load OpenGL functions. Running it requires a desktop session and a graphics driver
that supports OpenGL 3.3 core. The simulator and its tests build with the viewer disabled by default.

CMake defaults to `C:/libs/glfw-3.4/glfw-3.4` and `C:/libs/glad` on Windows.
For other locations, including a Linux desktop build, pass
`-DGLFW_SOURCE_DIR="path/to/glfw"` and `-DGLAD_ROOT="path/to/glad"` with
`-DNBODY_BUILD_VIEWER=ON` when configuring.
The GLAD tree must contain `include/glad/glad.h`, `src/glad.c`, and the generated
support headers for OpenGL 3.3 core or later.
Pass a run folder, `trajectory.bin`, or a CSV path to the viewer. A run folder
or its `trajectory.csv` path selects the binary when available. If the CSV is
newer, the viewer uses it to avoid opening a stale binary from an earlier run.
`run_all.ps1` uses the same selection, including with `-ViewOnly`. With a
single-config generator such as Make or Ninja, the viewer is
`build/visualization/nbody_viewer`.

| Control | Action |
| --- | --- |
| Space | Play or pause |
| R | Restart at frame zero |
| Up / Down | Double or halve playback speed |
| Left mouse drag | Orbit the view |
| Right or middle mouse drag | Pan |
| Mouse wheel or + / − | Zoom in or out |
| [ / ] | Decrease or increase particle size |
| T | Toggle trails |
| C | Center the camera on the sphere under the pointer and zoom in for inspection |
| F | Reset the camera to the fitted view |
| Esc or window close button | Close the viewer |

The viewer accepts the old six-column CSV header and uses a uniform display
radius for legacy files. Steps and timestamps start at zero and increase
between frames. Step numbers can have gaps. IDs within a frame must be unique
and ascending. At 1× speed, one simulation time unit plays in one real second.
The viewer interpolates positions between recordings for matching IDs.
Disappearing particles are held until the next recorded state, when newly
merged particles first appear.

The viewer opens a window before reading the trajectory. The loading screen
shows a progress bar, with the simulation name, stage, and percentage in the
title bar. The window stays responsive while loading the trajectory and fitting the
camera. Press Esc to cancel. Playback starts automatically after loading, and
the trajectory file closes as soon as it has been read. The terminal reports
file-reading, data-loading, and camera-fitting times separately. Loading errors
appear in the window title and terminal.

The perspective camera fits the trajectory using `camera_fit` on opening. Zoom ranges from
0.001× to 1,000,000× relative to the fitted view, with clipping planes that
adjust to viewing distance. To inspect a moving body at its current position,
pause playback, point at it, and press C. The viewer uses instanced
rendering for shaded, depth-tested spheres and draws a reference grid on the
world XY plane (`z = 0`). The red, green, and blue axes extend from the world
origin in the positive X, Y, and Z directions.
Trails use the sphere's base color and connect matching IDs across recorded
frames. The history covers approximately the same simulated time when fewer
frames are recorded. A merge between movable bodies starts a new trail. An absorbing fixed
body retains its ID across the merge. Playback loops without
connecting the last frame to the first. Trail geometry is capped at 200,000
segments per displayed frame.
The viewer keeps all recorded frames in memory, so frame count affects both
startup time and memory use.

## Convert saved trajectories

After building Release, run from the project root in PowerShell.

```powershell
powershell.exe -ExecutionPolicy RemoteSigned -File .\convert_saved.ps1
powershell.exe -ExecutionPolicy RemoteSigned -File .\convert_saved.ps1 -OutputInterval 10 -Overwrite
```

The script searches `saved_sim/` recursively and defaults to retaining every
existing frame. With `-OutputInterval N`, it retains the first frame, every
Nth existing frame after that, and the final frame. Recorded step numbers and
timestamps are preserved. Existing binaries are skipped unless `-Overwrite`
is given. The converter re-reads its temporary binary and checks the retained
frame and particle data before publishing it. The saved CSVs and
`trajectory.view.ini` files are preserved.

To convert one CSV on Windows, use
`build/Release/nbody_convert.exe path/to/trajectory.csv`. On Linux or Discovery,
use `./build/nbody_convert path/to/trajectory.csv`. Both accept
`--output-interval N` and `--overwrite`.

## Trajectory benchmark

Windows Release, AMD Ryzen 9 9950X, 200 random particles, seed 42, 3,000
integration steps, and collisions disabled. The full CSV and binary contain
the same 3,001 frames and 600,200 particle records. All recorded numerical
values matched exactly. Simulator write times are medians of five runs.
Viewer times are medians of seven warm-cache runs using the viewer's headless
`--benchmark-load <file>` option. Viewer loading time includes reading, decoding,
and camera fitting. Frame storage counts the trajectory vectors' allocated
capacity and excludes the rest of the process and GPU memory.

| Metric | CSV, interval 1 | Binary, interval 1 | Binary reduction | Binary, interval 10 | Reduction vs. full CSV |
| --- | ---: | ---: | ---: | ---: | ---: |
| File size (bytes) | 54,979,960 | 26,480,860 | 51.8% | 2,656,060 | 95.2% |
| File writing (s) | 1.318790 | 0.027735 | 97.9% | 0.003683 | 99.7% |
| Viewer loading (s) | 0.455363 | 0.030051 | 93.4% | 0.002921 | 99.4% |
| Viewer frame storage (bytes) | 24,151,880 | 24,151,880 | 0.0% | 2,420,640 | 90.0% |

For full CSV and full binary, respectively, file reading took 0.213695 s and
0.012763 s, data loading took 0.239098 s and 0.013780 s, and camera fitting took
0.003822 s and 0.003622 s. Phase medians are measured separately. The interval-10
column includes the effect of recording 301 frames. Use `output_format = binary`
for the binary-only write times.

```powershell
$sim = '.\build\Release\nbody_sim.exe'
$viewer = '.\build\visualization\Release\nbody_viewer.exe'
& $sim --mode random --particles 200 --seed 42 --steps 3000 --progress false --output-format csv --output-interval 1 --output-dir build/bench-csv
& $sim --mode random --particles 200 --seed 42 --steps 3000 --progress false --output-format binary --output-interval 1 --output-dir build/bench-binary
& $viewer --benchmark-load build/bench-csv/trajectory.csv
& $viewer --benchmark-load build/bench-binary/trajectory.bin
```

## Deploy and benchmark on USC Discovery

### 1. Transfer the repository

Connect to the USC network as directed by CARC. From WSL in the local repository,
set your NetID and use the transfer node to copy your working tree. The example
uses scratch space for active work. Copy results you want to retain to project
storage or back to your computer. [CARC Discovery setup and transfer guide](https://www.carc.usc.edu/user-guides/hpc-systems/discovery/getting-started-discovery)

```sh
NETID='your-netid'
REMOTE_REPO="/scratch1/$NETID/NBodySim"
ssh "$NETID@discovery.usc.edu" mkdir -p "$REMOTE_REPO"
rsync -av --exclude=.git/ --exclude=build/ --exclude=output/ --exclude=saved_sim/ \
  --exclude=.vs/ ./ "$NETID@hpc-transfer1.usc.edu:$REMOTE_REPO/"
ssh "$NETID@discovery.usc.edu"
```

If the desired revision is already available from a remote Git repository,
you can instead use `git clone YOUR_REPOSITORY_URL "$REMOTE_REPO"` on Discovery
with a destination that has no checkout yet. Copying the working tree also
transfers local changes.

### 2. Verify your account, nodes, and modules

On Discovery, use the following commands to identify your account, eligible
partition, node core counts and memory, and installed compiler, MPI, and CMake
modules. Select a compatible toolchain and use it for both building and
submitting. For comparable runs, choose the same node type. Verify the
launch plugin against both `srun --mpi=list` and your MPI module. CARC's
MPI guide explains the `SLURM_MPI_TYPE` module setting and when a UCX transport
override may be needed. [CARC job guide](https://www.carc.usc.edu/user-guides/hpc-systems/using-our-hpc-systems/running-jobs) · [CARC MPI guide](https://www.carc.usc.edu/user-guides/advanced-hpc-programming/mpi)

```bash
cd "/scratch1/$USER/NBodySim"
myaccount
sinfo -s
noderes -c
module avail

ACCOUNT='your-project-account'
PARTITION='your-eligible-cpu-partition'
COMPILER_MODULE='verified-compiler-module'
MPI_MODULE='verified-mpi-module'
CMAKE_MODULE='verified-cmake-module'
module purge
module load "$COMPILER_MODULE" "$MPI_MODULE" "$CMAKE_MODULE"
module list
command -v cmake c++ mpicxx
cmake --version
c++ --version
mpicxx -show
mpiexec --version
srun --version
srun --mpi=list
printf 'Module launcher setting: %s\n' "${SLURM_MPI_TYPE:-unset}"
export NBODY_MPI_PLUGIN='verified-plugin'

# Example time and per-node memory requests. Adjust to your allocation and workload.
site=(--account="$ACCOUNT" --partition="$PARTITION" --time=00:30:00 --mem=4G)
# If you have verified a common node feature, add it to every comparable job:
# site+=(--constraint=verified-node-feature)
export NBODY_RESULTS_DIR="$PWD/build/discovery-results"
```

Replace the placeholders and adjust the time and memory requests. The selected nodes
must have room for `ceil(ranks / nodes) × threads` physical cores per node.
Module names, available hardware, and usable job limits depend on your
allocation. If your chosen toolchain provides the MPI wrapper under another
name, set `MPICXX` before building.

### 3. Build and test on a compute node

```bash
mkdir -p build
sbatch --wait "${site[@]}" --export=ALL --nodes=1 --ntasks=8 --cpus-per-task=1 \
  --threads-per-core=1 --job-name=nbody-build --output='build/discovery-build-%j.log' \
  --wrap='bash scripts/discovery/build.sh all'
```

`build.sh all` builds Release with MPI, OpenMP, and tests enabled and the
viewer disabled, then runs CTest in `build/discovery`. Use `build` or `test`
in place of `all` to run just that phase. An optional second argument sets
the build directory. Set `NBODY_BUILD_DIR` when submitting jobs from an
alternate build. Keep the build and results directories on a filesystem
shared by every allocated node. CTest uses CMake's MPI launcher, usually
`mpiexec`, and caps its registered rank counts using the build allocation's
task count. The eight-core job should register `mpi_workflow_1`,
`mpi_workflow_2`, `mpi_workflow_4`, and `mpi_workflow_8`. These compare
MPI and Hybrid trajectories against Serial and OpenMP. The build helper
fails the test phase if Serial/OpenMP workflow coverage or the two-rank
MPI workflow is missing. Use a fresh build directory when changing toolchains.
If the MPI wrapper uses a different compiler from the default `c++`, set
`CXX` to the matching underlying compiler before configuring.
With the same modules loaded, run `ldd build/discovery/nbody_sim` and check
for the MPI and OpenMP runtimes, missing libraries, and any OpenGL linkage.

### 4. Submit a run

`submit.sh` takes backend, nodes, total ranks, threads per rank, and config.
Pass site options after the config. Start with the small trajectory smoke
case to exercise Slurm's `srun` launch path for the four CPU backends. MPI and hybrid
jobs require the verified `NBODY_MPI_PLUGIN` and check that the launch
creates one communicator with the requested rank
count before writing trajectories.
The wrapper requests one hardware thread per core. The job binds ranks to
cores and sets the OpenMP team size from the allocation. [Slurm CPU management](https://slurm.schedmd.com/cpu_management.html)

```bash
unset NBODY_CASE NBODY_SCALING NBODY_BASE_WORKERS
export NBODY_BENCHMARK=0 NBODY_TRAJECTORY=1 NBODY_REPETITIONS=1
cfg=scripts/discovery/smoke.ini
bash scripts/discovery/submit.sh serial 1 1 1 "$cfg" "${site[@]}" --wait
bash scripts/discovery/submit.sh openmp 1 1 2 "$cfg" "${site[@]}" --wait
bash scripts/discovery/submit.sh mpi    1 2 1 "$cfg" "${site[@]}" --wait
bash scripts/discovery/submit.sh hybrid 1 2 2 "$cfg" "${site[@]}" --wait

# After the one-node checks pass, validate cross-node MPI and Hybrid.
bash scripts/discovery/submit.sh mpi    2 2 1 "$cfg" "${site[@]}" --wait
bash scripts/discovery/submit.sh hybrid 2 2 2 "$cfg" "${site[@]}" --wait
unset NBODY_BENCHMARK NBODY_TRAJECTORY NBODY_REPETITIONS
```

For each job, check that `sacct` reports `COMPLETED` and `0:0`, and that
`rep-0001/exit-status.txt` contains `0`. Check `stdout.log` for
`Completed: 1/1` and `environment.txt` for the requested backend and thread
count. CTest checks actual OpenMP and Hybrid thread counts. For MPI and Hybrid, check
`mpi-probe.out` for one two-rank communicator and inspect `stderr.log` for
CPU binding. For the two-node jobs, confirm two distinct hostnames in
`hardware.txt`. From an allocated compute shell, compare each Parallel
trajectory against the Serial trajectory using the built-in test comparator.
Substitute the trajectory paths from each job's printed results directory.

```bash
build/discovery/tests/nbody_trajectory_tests \
  "$SERIAL_ATTEMPT/rep-0001/output/discovery_smoke/trajectory.bin" \
  "$PARALLEL_ATTEMPT/rep-0001/output/discovery_smoke/trajectory.bin" 1 2e-11
```

For help verifying Discovery, capture the loaded module list, compiler and
MPI wrapper output, Slurm version and plugin list from step 2, the
build job log, and `ldd` output. For a failed smoke job, include its Slurm stdout/stderr,
`environment.txt`, MPI probe logs when present, and the failing repetition
logs. Redact account and user identifiers as needed.

### CUDA on Discovery

Use the Discovery GCC 13.3.0, Open MPI 5.0.5, CMake 3.29.4, and CUDA 12.6.3
modules. Confirm their module names with `module spider` and load the same
modules before building, testing, and submitting jobs. Use
`sinfo -p gpu -o '%P %G %f'` to check the GPU types your partition advertises.
The example selects an A100 (compute capability 8.0). Change the Slurm GPU
type and CUDA architecture together for a different model.
[CARC GPU guide](https://www.carc.usc.edu/user-guides/advanced-hpc-programming/gpu-programming) ·
[NVIDIA compute capability list](https://developer.nvidia.com/cuda-gpus)

```bash
module purge
module load gcc/13.3.0 openmpi/5.0.5 cmake/3.29.4 cuda/12.6.3
module list
nvcc --version
mpicxx -show
export CXX="$(command -v g++)" CUDAHOSTCXX="$(command -v g++)"
export NBODY_CUDA_ARCHITECTURES=80 NBODY_GPU_TYPE=a100
mkdir -p build
gpu_site=(--account="$ACCOUNT" --partition=gpu --time=00:30:00 --mem=4G)

sbatch --wait "${gpu_site[@]}" --export=ALL --nodes=1 --ntasks=8 --cpus-per-task=1 \
  --gres="gpu:$NBODY_GPU_TYPE:1" --threads-per-core=1 \
  --job-name=nbody-cuda-test --output='build/discovery-cuda-test-%j.log' \
  --wrap='nvidia-smi -L && NBODY_ENABLE_CUDA=ON bash scripts/discovery/build.sh all build/discovery-cuda'

export NBODY_BUILD_DIR="$PWD/build/discovery-cuda"
NBODY_BENCHMARK=0 NBODY_TRAJECTORY=1 NBODY_REPETITIONS=1 NBODY_CASE= NBODY_SCALING=fixed \
  bash scripts/discovery/submit.sh cuda 1 1 1 scripts/discovery/smoke.ini "${gpu_site[@]}" --wait
```

The GPU build includes all 18 CPU/MPI tests plus `cuda_workflow`. The CUDA
submission requests one GPU with `--gres=gpu:1`, or a typed GPU when
`NBODY_GPU_TYPE` is set. Check the GPU name and visibility in `hardware.txt`,
verify the repetition's exit status, and compare its trajectory with the
Serial smoke run using the same comparator as above. CUDA uses `srun --mpi=none`.

To collect a compute-only CUDA CSV through Slurm, add
`NBODY_BENCHMARK=1 NBODY_TRAJECTORY=0 NBODY_CASE=random_1000` to the
submission command and use `benchmarks/discovery.ini`. For speedup comparisons,
run the Serial baseline from the same CUDA-enabled binary on the same GPU
node using the matching benchmark command above. CUDA supports fixed-size
workloads on a single GPU.

### Automated benchmark campaigns

From the Discovery login shell, load the modules in [CUDA on Discovery](#cuda-on-discovery)
and build `build/discovery-cuda` with CUDA, MPI, and OpenMP enabled. Use the
same modules when submitting a campaign. The launchers use Python 3.8+ and
call the existing Slurm submitter from the login node. They submit separate
compute jobs for each layout. CUDA jobs request one A100. CPU jobs use
`main` by default and can use `--cpu-partition debug` for small batches.
The defaults use account `anakano_429` and MPI plugin `pmix_v5`.

```bash
# Preview the preliminary plan. Choose a new directory on shared storage.
PRELIM="/scratch1/$USER/nbody-bench/prelim-01"
bash scripts/discovery/benchmark_test.sl --directory "$PRELIM"

# Submit up to 20 of its planned jobs. Repeat to submit more as queue space opens.
python3 scripts/discovery/benchmark_suite.py submit "$PRELIM" --limit 20
squeue -u "$USER"

# Refresh job accounting and reports during or after the runs.
python3 scripts/discovery/benchmark_report.py "$PRELIM"
```

Both launchers accept `--submit` to create and submit a new plan in one
command. Without it, the launcher creates files only. The preliminary run
uses exactly 100 integration steps at the original time step, with at most
two nodes by default. It samples the collision-free scaling case at all
three sizes, a merging case, and a custom simulation. The full run covers
the original durations and time steps. Preview it after reviewing the
preliminary results and submit it separately.

```bash
FULL="/scratch1/$USER/nbody-bench/full-01"
bash scripts/discovery/benchmark_full.sl --directory "$FULL" --cpu-time 02:00:00 \
  --exclude '*.1000.serial.*' --max-nodes 8
# Review manifest.json, then submit the configurations you approved.
python3 scripts/discovery/benchmark_suite.py submit "$FULL" --limit 20
```

The exclusions above are examples. Omit them for the full matrix. Excluding
a Serial baseline leaves speedup and efficiency blank for its workload. The
manifest records exclusions, layouts, and job IDs. Run the reporter with
`--offline` before submission for a CSV view of the plan.
Use `--case NAME` (repeatable), `--sizes 100 500 1000`, or
`--exclude 'JOB-ID-GLOB'` to select work. Use `--cpu-time`, `--gpu-time`,
`--mem-gib` (per node), and `--max-cores-per-node` to bound job resources.
`--mpi-ranks-per-node`, `--hybrid-ranks-per-node`, and `--hybrid-threads`
control the layouts that add resources across nodes. Use `--cpu-constraint`
with a verified Slurm node feature to keep CPU model consistent across
layouts. Check partition limits and account usage before submitting larger
batches. [CARC Running Jobs](https://www.carc.usc.edu/user-guides/hpc-systems/using-our-hpc-systems/running-jobs)

By default, each campaign generates `benchmark_100.txt`, `benchmark_500.txt`,
and `benchmark_1000.txt` from `simulations.txt`. Pass any positive integer
counts with `--sizes`, for example `--sizes 75 350 1250`. The campaign
generates a file for each distinct requested size. Only the generated count in
random-mode cases changes in those files. Manual particles remain intact
and still count toward the total. Each unchanged non-random simulation is
measured once per baseline backend. The job-specific inputs under `cases/`
apply the 100-step limit for preliminary runs and the output settings for
targeted I/O comparisons.

The default strong, weak, placement, and I/O case is `bang_medium` with
1,000 generated particles. The strong runs compare 1–16 cores on one node
and additional cores as MPI and Hybrid add nodes. The placement runs hold
16 total cores fixed. MPI can span up to 16 nodes in this comparison.
Hybrid keeps multiple threads per rank, so its default 16-core placement
series extends to eight nodes. Weak scaling keeps logical pairs per core
approximately constant by choosing the nearest count satisfying
`N(N−1) ∝ cores`. It uses a collision-free random case without manual
particles so the pair count stays constant over time. Use `--scaling-case`
and `--scaling-size` to select the representative workload. The scaling size
defaults to the largest value in `--sizes`. An explicit positive count outside
that list adds a config and baseline runs for the scaling case when selected.
A one-particle case has no gravitational pairs, so it omits weak scaling.
The I/O trials compare no output, CSV, and binary for Serial and CUDA.
`--io-max-frames` caps the number of frames per trajectory, including the
initial and final frames. The default is 101. Campaigns, jobs, and
repetitions write to separate directories.

**Review and retrieve results.** `measurements.csv` retains each planned
repetition and its outcome. `summary.csv` reports medians only after five
valid repetitions and includes Slurm allocations, elapsed time, memory,
and resource estimates when available. `sacct.txt` retains raw accounting.
The job directories include the effective config, hardware and module
details, per-rank CPU binding, GPU visibility, benchmark CSVs, and any
requested trajectories. If Slurm reporting lags, rerun the reporter. An
interrupted submission marked `submitting` needs reconciliation with
`squeue` or `sacct` before retrying. The submitter will not send that job
again automatically.

In the preliminary summary, compare `projected_full_job_s` (all five
repetitions) against the intended wall limit, and review
`projected_full_service_units` before submitting the corresponding full
configuration. Projections scale the measured compute time by steps and
writing time by frames. `projected_over_time_limit` flags projections above
that job's configured time limit. Changing collision rates, merges, and filesystem
or network contention can make these estimates inaccurate. The report uses
published CARC rates for estimated service units and includes accounting
TRES separately. Use `myaccount` or `sshare` for official account usage.
[CARC allocation rates and usage commands](https://www.carc.usc.edu/user-guides/hpc-systems/using-our-hpc-systems/running-jobs#14-account-limits)

Speedup uses the Serial median for the same effective workload and output
policy. CPU comparisons also require a matching recorded CPU model.
Parallel efficiency divides speedup by requested CPU cores. CUDA speedup
is separate and records the Serial CPU model alongside the GPU job's
hardware. Weak efficiency uses the one-node run for the same backend and
layout family, normalized by measured logical pairs per core.

Transfer the campaign directory with `rsync` or `scp` from
`hpc-transfer1.usc.edu`. Generate the reports on Discovery before omitting
large trajectory files from the transfer. Install Matplotlib in the Python
environment used for plotting, then run the plotter. Use `--case` and
`--size` to select a workload. Without `--size`, fixed-workload charts prefer
a completed scaling or I/O size, otherwise the largest completed baseline size.

```bash
# From the local checkout, set the remote campaign path to match your run.
NETID='your-netid'
REMOTE_CAMPAIGN="/scratch1/$NETID/nbody-bench/prelim-01"
LOCAL_CAMPAIGN="./nbody-bench-prelim-01"
rsync -av --exclude='trajectory.csv' --exclude='trajectory.bin' --exclude='/bin/' \
  "$NETID@hpc-transfer1.usc.edu:$REMOTE_CAMPAIGN/" "$LOCAL_CAMPAIGN/"
python3 scripts/discovery/benchmark_plots.py "$LOCAL_CAMPAIGN" --case bang_medium --size 1000
python3 -m unittest discover -s tests -p test_benchmark_suite.py
```

### 5. Run the benchmark sweeps manually

`benchmarks/discovery.ini` provides fixed-seed runs from 1,000 to 8,000
particles and a 4,000-particle collision comparison with matching initial
conditions. Set `NBODY_BENCHMARK=1` for compute-only runs. The job disables
trajectory output in benchmark mode. `NBODY_REPETITIONS` defaults to one.
`NBODY_CASE` selects one simulation by name, and leaving it unset runs all cases.
Choose the sweeps you need after validating the smoke run.

```bash
export NBODY_BENCHMARK=1 NBODY_REPETITIONS=5
cfg=benchmarks/discovery.ini
submit=(bash scripts/discovery/submit.sh)

# Particle counts and collision cost at a fixed parallel layout.
for case_name in random_1000 random_4000 random_8000 random_4000_collisions; do
  NBODY_CASE="$case_name" "${submit[@]}" openmp 1 1 8 "$cfg" "${site[@]}"
done

# Strong scaling. Hold particle count and steps fixed, and vary workers.
export NBODY_CASE=random_4000
"${submit[@]}" serial 1 1 1 "$cfg" "${site[@]}"
for workers in 2 4 8; do
  "${submit[@]}" openmp 1 1 "$workers" "$cfg" "${site[@]}"
  "${submit[@]}" mpi 1 "$workers" 1 "$cfg" "${site[@]}"
done
"${submit[@]}" hybrid 1 2 4 "$cfg" "${site[@]}"
"${submit[@]}" hybrid 1 4 2 "$cfg" "${site[@]}"

# Node-count comparison at the same total worker count.
for nodes in 1 2; do
  "${submit[@]}" mpi "$nodes" 8 1 "$cfg" "${site[@]}"
  "${submit[@]}" hybrid "$nodes" 4 2 "$cfg" "${site[@]}"
done

# Weak scaling from 1,000 particles and one baseline worker.
export NBODY_CASE=random_1000
for workers in 1 2 4 8; do
  NBODY_SCALING=weak NBODY_BASE_WORKERS=1 \
    "${submit[@]}" mpi 1 "$workers" 1 "$cfg" "${site[@]}"
done
unset NBODY_BENCHMARK NBODY_REPETITIONS NBODY_CASE
```

Weak scaling chooses the nearest particle count whose `N(N−1)/2` pair
count grows with the requested worker count. Thus the particle count grows
roughly with the square root of the worker count. The job writes the resolved
configuration alongside the results. Keep time step, step count, and seed
fixed, and use the collision-disabled case for weak scaling. Compare medians
of `execution_s`, check `pair_evaluations` and `total_workers`, and retain
the hardware and affinity logs with the CSVs. Strong scaling uses
`T_baseline / T_run` for speedup. For weak scaling from one worker, the same
time ratio gives weak-scaling efficiency at approximately constant work per worker.

### 6. Monitor jobs and retrieve results

```bash
squeue -u "$USER"
JOB_ID=your-job-id
sacct -j "$JOB_ID" --format=JobID,State,Elapsed,AllocCPUS,NodeList,ExitCode
# Run only when you want to cancel that job:
# scancel "$JOB_ID"
```

The submitter prints a unique job directory under `NBODY_RESULTS_DIR` or
`build/discovery-results`. Look for `slurm-<jobid>.out` and `.err` there.
Each attempt has an effective config, build and run environment logs, and
`hardware.txt` with CPU and memory information per node. Each repetition has
its own stdout, stderr, exit status, and raw `benchmark.csv` or `output/`.
Slurm affinity masks are in `stderr.log`. A failed repetition stops the job
and preserves any earlier results.

To retrieve trajectories from Windows PowerShell, copy the repetition's
`output` folder and point the viewer at a simulation directory inside it.
The transfer includes any visualization sidecars. Use a fresh local destination.

```powershell
$NetId = 'your-netid'
$RemoteOutput = '/scratch1/your-netid/NBodySim/build/discovery-results/your-job/your-attempt/rep-0001/output'
scp -r "${NetId}@hpc-transfer1.usc.edu:${RemoteOutput}" .\discovery-output
.\build\visualization\Release\nbody_viewer.exe .\discovery-output\your-simulation-name
```

CUDA execution and speedup on Discovery depend on the GPU allocation and
should be verified with the GPU test and smoke job above.
