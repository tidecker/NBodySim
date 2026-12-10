# NBodySim benchmark campaign

Analyzed **286** jobs and **1430** timed repetitions from **286** planned jobs. Baseline coverage is **50** workloads across **20** simulation scenarios.

## Methodology and hardware

- CPU models: AMD EPYC 7513 32-Core Processor.
- GPU models: NVIDIA A100-PCIE-40GB.
- Phases: full. Partitions: gpu, main. MPI plugin: `pmix_v5`.
- Baseline generated counts: 100, 500, 1000. Total initial count includes manual bodies. Preset and custom cases without a generated count retain their original count.
- Timed steps: 30000, 35000, 40000, 60000. Time steps: 0.001.
- Simulator SHA-256: `2693650c7e72d76008534d6f562a63feb77dfb5aac44bf2d3aeaa1d572c562bf`.
- A workload is keyed by its effective configuration hash, phase, scenario, counts, steps, time step, collision flag, and output policy. CPU speedups additionally require a matching CPU model. CUDA speedup uses the CPU Serial baseline and never contributes to CPU efficiency.
- Aggregate comparisons include one baseline layout per backend per workload and split by layout and recorded hardware. Strong, weak, placement, and I/O variants do not add aggregate weight.

## Summary

| Cohort | Backend | Nodes × ranks/node × threads/rank | Matched workloads | Geometric mean speedup | Fastest credits |
| ---: | --- | --- | ---: | ---: | ---: |
| 1 | Serial | 1 × 1 × 1 | 50 | 1.00× | 2 |
| 1 | OpenMP | 1 × 1 × 4 | 50 | 1.80× | 19 |
| 1 | MPI | 1 × 4 × 1 | 50 | 1.76× | 14 |
| 1 | Hybrid | 1 × 2 × 2 | 50 | 1.68× | 6 |
| 1 | CUDA | 1 × 1 × 1 | 50 | 1.08× | 9 |

- Cohort 1 contains 50 matched workloads. OpenMP has the highest geometric mean speedup (1.80×), and OpenMP has the largest fastest-run share (19 workload credits).
- Median within-job relative IQR by backend: Serial 0.32%, OpenMP 0.68%, MPI 0.64%, Hybrid 0.80%, CUDA 0.36%.
- Serial output for bang medium · 1000 gen. / 1000 total used 38.4% as many bytes in binary as in CSV at the same 101-frame cadence.
- CUDA output for bang medium · 1000 gen. / 1000 total used 38.4% as many bytes in binary as in CSV at the same 101-frame cadence.

### Estimated service unit totals

| Backend | Matched baseline | Entire campaign |
| --- | ---: | ---: |
| Serial | 380.07 (50/50 jobs) | 406.23 (52/52 jobs) |
| OpenMP | 569.50 (50/50 jobs) | 616.05 (54/54 jobs) |
| MPI | 595.25 (50/50 jobs) | 1,258.27 (65/65 jobs) |
| Hybrid | 576.42 (50/50 jobs) | 1,365.80 (63/63 jobs) |
| CUDA | 1,104.33 (50/50 jobs) | 1,122.67 (52/52 jobs) |

## Coverage and limitations

- Summary states: completed 286. Missing summary jobs: 0. Completed rows rejected by consistency checks: 0.
- Matched workload coverage: 50/50. Unavailable or incomparable heatmap cells: 0. Timing breakdown exclusions: 0.
- Comparisons describe the recorded node layouts and GPU model. CPU and GPU accelerator throughput are not normalized to a common core count. Job-level measurements do not establish causal effects.
- Collision modes were read from a SHA-256-matched source configuration.
- Slurm accounting and named timing phases are shown only where available. Named phases do not identify GPU kernel-only time or the cause of any unattributed time.

## Speedup heatmap

![Speedup by workload · page 1](figures/speedup_heatmap_1.png)

Each row uses its own Serial median. A dash marks a missing, ambiguous, or CPU-incomparable result.

![Speedup by workload · page 2](figures/speedup_heatmap_2.png)

Each row uses its own Serial median. A dash marks a missing, ambiguous, or CPU-incomparable result.

![Speedup by workload · page 3](figures/speedup_heatmap_3.png)

Each row uses its own Serial median. A dash marks a missing, ambiguous, or CPU-incomparable result.


## Aggregate backend performance

![Geometric mean speedup · 50 workloads](figures/overall_speedup.png)

Every workload has equal weight. All backends use the same matched workload set within a layout and hardware cohort.

![Which backend was fastest? · 50 workloads](figures/backend_wins.png)

The lowest median execution time wins. Exact ties split a workload’s credit equally.

![Speedup across workloads](figures/speedup_distribution.png)

Boxes show the middle 50%. Diamonds mark medians, including the Serial baseline. Whiskers extend to 1.5 times the interquartile range; dots are outliers.

![Speedup by generated particle count](figures/speedup_by_particles.png)

Each point is the geometric mean of workload-level ratios. The right panel uses each workload’s own Serial gravity timing. The measured phase can include transfers, reductions, and MPI communication, so it is not GPU kernel-only time.

![Gravity speedup across 50 matched workloads](figures/gravity_speedup.png)

Includes generated, preset, and custom workloads with positive gravity timings for every backend. Diamonds show medians. Values are relative to each workload’s Serial gravity phase.


## Runtime and computation

![Runtime as generated particle count increases](figures/runtime_vs_particles.png)

Thin lines follow individual scenarios. Bold lines are geometric means of the same scenarios at every plotted size. Fixed-size presets and custom workloads remain in the aggregate and heatmap.

![Where execution time goes](figures/computation_breakdown.png)

Shares are calculated per repetition and averaged per job, then across matched workloads. Unattributed is the residual after named phases. MPI timers are excluded from the stack because they overlap other phases.

![Performance across collision settings](figures/collision_impact.png)

Descriptive strata of workload-level speedups. Cases may also differ in initial conditions, duration, or particle evolution. Differences between strata do not isolate the effect of collisions.


## CPU scaling and placement

![Strong scaling and CPU efficiency · bang medium · 1000 gen. / 1000 total](figures/strong_scaling_1.png)

CPU: AMD EPYC 7513 32-Core Processor. Dotted references show ideal scaling from the matching Serial run. Efficiency divides speedup by total requested CPU cores.

![Weak scaling · bang medium](figures/weak_scaling_1.png)

Efficiency is the one-node runtime divided by current runtime, multiplied by the ratio of current to reference logical pairs per core. Missing one-node references leave efficiency unavailable.

![Node distribution at 16 total CPU cores](figures/node_distribution_1.png)

bang medium · 1000 gen. / 1000 total on AMD EPYC 7513 32-Core Processor. Only node and rank placement vary within each fixed-core series.


## Trajectory output

![Trajectory output cost · bang medium · 1000 gen. / 1000 total](figures/output_optimization_1.png)

Jobs are grouped by scenario and layout. Output runs requested 101 frames. Blank bars indicate unavailable measurements; no-output writing time and size may be zero.


## Resources and variability

![Resource use and throughput per allocation](figures/resource_efficiency.png)

Each observation is one Slurm job covering five repetitions. Allocation time includes job overhead. Service units are estimates from the supplied report; CPU and GPU hours use separate units.

![Runtime variability over five repetitions](figures/runtime_variability.png)

Each observation is one job. The interquartile range is the fourth minus the second ordered runtime. Boxes summarize that fraction across all completed jobs, including scaling and I/O trials.

![Total estimated service units by backend](figures/total_service_units.png)

The matched baseline uses equivalent workloads across all five backends. Entire campaign includes every recorded allocation with an estimate, including scaling and I/O jobs. Counts and missing accounting are shown in the table.

## Reproduce the report

From the repository root with the three campaign files present:

```bash
python -m pip install matplotlib
python scripts/discovery/benchmark_plots.py . --all
```

Pass a different campaign directory or `--out` to write a separate report.
