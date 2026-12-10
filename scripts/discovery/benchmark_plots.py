"""Plot completed benchmark medians from one campaign's summary.csv."""

import argparse
import csv
from pathlib import Path


def default_size(rows):
    for experiments in ({"strong", "placement", "io"}, {"backends"}):
        sizes = [row["generated_particles"] for row in rows if experiments.intersection(row["experiments"].split("|"))]
        if sizes:
            return max(sizes, key=lambda n: int(n or 0))
    return max((row["generated_particles"] for row in rows), key=lambda n: int(n or 0))


def plot(directory, case, size, destination):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    with (directory / "summary.csv").open(newline="", encoding="utf-8") as file:
        completed = [row for row in csv.DictReader(file) if row["status"] == "completed"]
    if not completed:
        raise ValueError("There are no completed five-repetition measurements to plot.")
    case = case or next((row["case"] for row in completed if row["case"] == "bang_medium"), completed[0]["case"])
    cases = [row for row in completed if row["case"] == case]
    if not cases:
        raise ValueError(f"No completed results for {case}")
    size = str(size) if size is not None else default_size(cases)
    destination = destination or directory / "graphs" / f"{case}-{size or 'original'}"
    destination.mkdir(parents=True, exist_ok=True)
    fixed = [row for row in cases if row["generated_particles"] == size]
    if not fixed:
        raise ValueError(f"No completed results for {case} at size {size}")

    def subset(rows, experiment, output="none"):
        return [row for row in rows if experiment in row["experiments"].split("|") and
                (output is None or row["output"] == output)]

    def save(fig, name, title):
        size_label = f" · {size} generated" if size and name not in ("runtime_vs_particles", "weak_scaling") else ""
        fig.suptitle(f"{title} · {case}{size_label}")
        fig.tight_layout()
        fig.savefig(destination / f"{name}.png", dpi=160)
        plt.close(fig)

    def lines(rows, name, title, x, y, xlabel, ylabel, series, logx=False):
        groups = {}
        for row in rows:
            if row.get(x) and row.get(y):
                groups.setdefault(series(row), []).append((float(row[x]), float(row[y])))
        if not groups:
            return
        fig, axis = plt.subplots(figsize=(8, 4.8))
        for key, points in sorted(groups.items()):
            px, py = zip(*sorted(points))
            axis.plot(px, py, marker="o", label=key)
        if logx:
            axis.set_xscale("log", base=2 if x in ("cores", "nodes") else 10)
        axis.set(xlabel=xlabel, ylabel=ylabel)
        axis.legend(fontsize="small")
        axis.grid(alpha=0.25)
        save(fig, name, title)

    def bars(axis, rows, metric, ylabel, label):
        available = [row for row in rows if row.get(metric)]
        if available:
            axis.bar([label(row) for row in available], [float(row[metric]) for row in available])
            axis.tick_params(axis="x", labelrotation=25)
        else:
            axis.text(0.5, 0.5, "No comparable results", transform=axis.transAxes, ha="center")
        axis.set_ylabel(ylabel)
        axis.grid(axis="y", alpha=0.25)

    def layout(row):
        series = f"{row['backend']} · {row['nodes']} node(s)"
        return series + f" · {row['threads']} threads/rank" if row["backend"] == "hybrid" else series

    def io_layout(row):
        return f"{row['backend']} / {row['output']}"

    runtime = subset(fixed, "backends")
    lines(subset(cases, "backends"), "runtime_vs_particles", "Runtime versus particle count",
          "median_initial_particles", "median_execution_s", "Initial particles", "Execution (s)",
          lambda row: row["backend"], logx=True)

    if runtime:
        fig, axis = plt.subplots(figsize=(8, 4.8))
        bars(axis, runtime, "median_execution_s", "Execution (s)", lambda row: row["backend"])
        save(fig, "runtime_by_backend", "Runtime by backend")
        fig, (cpu_axis, gpu_axis) = plt.subplots(1, 2, figsize=(9, 4.8))
        bars(cpu_axis, runtime, "serial_speedup", "CPU speedup versus Serial", lambda row: row["backend"])
        bars(gpu_axis, runtime, "cuda_speedup", "CUDA speedup versus Serial", lambda row: row["backend"])
        save(fig, "speedup", "Speedup for equivalent workloads")

    strong = subset(fixed, "strong")
    lines(strong, "strong_scaling", "Strong scaling", "cores", "median_execution_s",
          "Total requested CPU cores", "Execution (s)", layout, logx=True)
    lines(strong, "parallel_efficiency", "CPU parallel efficiency", "cores", "cpu_efficiency",
          "Total requested CPU cores", "Speedup / CPU cores", layout, logx=True)
    lines(subset(cases, "weak"), "weak_scaling", "Weak scaling", "cores", "weak_efficiency",
          "Total requested CPU cores", "Work-normalized weak efficiency", layout_backend, logx=True)
    lines(subset(fixed, "placement"), "node_placement", "Node placement at 16 total CPU cores",
          "nodes", "median_execution_s", "Nodes", "Execution (s)", layout_backend, logx=True)

    io_rows = subset(fixed, "io", output=None)
    if io_rows:
        fig, axes = plt.subplots(3, 1, figsize=(9, 10))
        for axis, metric, ylabel in zip(axes, ("median_execution_s", "median_file_writing_s",
                                              "median_trajectory_bytes"), ("Execution (s)", "Writing (s)", "Bytes")):
            bars(axis, io_rows, metric, ylabel, io_layout)
        save(fig, "trajectory_output", "Trajectory output cost")

    if runtime:
        fig, axes = plt.subplots(3, 1, figsize=(9, 10))
        for axis, metric, ylabel in zip(axes, ("cpu_core_hours", "gpu_hours", "estimated_service_units"),
                                        ("Allocated CPU core-hours", "Allocated GPU-hours", "Estimated service units")):
            bars(axis, runtime, metric, ylabel, lambda row: row["backend"])
        save(fig, "resources", "Slurm job allocation and consumption")
    print(destination)


def layout_backend(row):
    return f"{row['backend']} · {row['threads']}t"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--case")
    parser.add_argument("--size", type=int, help="generated count for fixed-workload charts")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--all", action="store_true", help="generate the campaign report under docs/benchmarks")
    args = parser.parse_args()
    try:
        if args.all:
            if args.case is not None or args.size is not None:
                parser.error("--all covers the entire campaign. Omit --case and --size.")
            from benchmark_analysis import campaign_report
            campaign_report(args.directory, args.out)
        else:
            plot(args.directory, args.case, args.size, args.out)
    except ImportError as error:
        parser.exit(1, f"Plotting requires Matplotlib: {error}\n")
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
