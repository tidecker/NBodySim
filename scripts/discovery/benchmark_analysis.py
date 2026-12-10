"""Campaign-wide analysis for benchmark_plots.py --all."""

from collections import Counter, defaultdict
import csv
import hashlib
import json
import math
from pathlib import Path
from statistics import median


ROOT = Path(__file__).resolve().parents[2]
BACKENDS = ("serial", "openmp", "mpi", "hybrid", "cuda")
LABELS = dict(zip(BACKENDS, ("Serial", "OpenMP", "MPI", "Hybrid", "CUDA")))
COLORS = dict(zip(BACKENDS, ("#526174", "#007d89", "#355bb0", "#7d4a9e", "#4d791c")))


def read_csv(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def number(row, field):
    try:
        value = float(row.get(field, ""))
    except (ValueError, TypeError):
        return None
    return value if math.isfinite(value) and value >= 0 else None


def runtime(row):
    return number(row, "median_execution_s")


def tagged(row, tag):
    return tag in row["experiments"].split("|")


def workload(row, include_output=True):
    fields = ("phase", "case", "mode", "generated_particles", "manual_particles",
              "steps", "dt", "collisions_enabled", "median_initial_particles")
    if include_output:
        fields += ("output", "frames", "workload")
    return tuple(row[field] for field in fields)


def layout(row):
    return tuple(row[field] for field in ("nodes", "ranks_per_node", "threads", "cpu_models", "gpu_models"))


def compatible_cpu(row, reference):
    return bool(row["cpu_models"]) and row["cpu_models"] == reference["cpu_models"]


def speedup(row, reference, metric="median_execution_s"):
    if not reference or workload(row) != workload(reference):
        return None
    if row is not reference and row["backend"] != "cuda" and not compatible_cpu(row, reference):
        return None
    elapsed, baseline = number(row, metric), number(reference, metric)
    return baseline / elapsed if elapsed and baseline else None


def geometric_mean(values):
    return math.exp(math.fsum(math.log(value) for value in values) / len(values))


def balanced_pages(rows, maximum):
    if rows:
        count = math.ceil(len(rows) / maximum)
        for index in range(count):
            yield rows[index * len(rows) // count:(index + 1) * len(rows) // count]


def measured_total(rows, field):
    values = [value for row in rows if (value := number(row, field)) is not None]
    return (math.fsum(values), len(values)) if values else (None, 0)


def multiplier(value, _position=None):
    return f"{value:g}×"


def baseline_groups(rows):
    groups = defaultdict(lambda: defaultdict(list))
    for row in rows:
        if tagged(row, "backends") and row["output"] == "none":
            groups[workload(row)][row["backend"]].append(row)
    return groups


def matched_cohorts(groups):
    cohorts = defaultdict(list)
    for group in groups.values():
        if any(len(group.get(backend, ())) != 1 for backend in BACKENDS):
            continue
        rows = {backend: group[backend][0] for backend in BACKENDS}
        if all(speedup(row, rows["serial"]) is not None for row in rows.values()):
            cohorts[tuple(layout(rows[backend]) for backend in BACKENDS)].append(rows)
    return cohorts


def timing_parts(row):
    fields = ("gravity_s", "collision_processing_s", "integration_s", "initialization_s", "file_writing_s")
    parts = [number(row, field) for field in fields]
    elapsed = number(row, "execution_s")
    if not elapsed or None in parts:
        return None
    residual = elapsed - math.fsum(parts)
    if residual < -elapsed * 1e-8:
        return None
    return [value / elapsed for value in [*parts, max(0, residual)]]


def collision_modes(directory, manifest):
    from benchmark_suite import read_cases

    for path in dict.fromkeys((directory / "simulations.txt", ROOT / "simulations.txt")):
        if path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == manifest.get("source_sha256"):
            _, cases = read_cases(path)
            return {case.name: case.settings.get("collision_type", "elastic") for case in cases}
    return {}


def model_list(rows, field):
    return ", ".join(sorted({row[field] for row in rows if row.get(field)})) or "unavailable"


def scaling_figures(rows, serials, plt, save, work_label, scalar_formatter, func_formatter, np):
    section = "CPU scaling and placement"

    def grouped(tag, key):
        groups = defaultdict(list)
        for row in rows:
            if tagged(row, tag):
                groups[key(row)].append(row)
        return groups.values()

    def cpu_axis(axis, xlabel, ylabel, counts):
        axis.set(xscale="log", xlabel=xlabel, ylabel=ylabel)
        ticks = sorted(set(counts))
        if len(ticks) <= 10:
            axis.set_xticks(ticks, [str(count) for count in ticks])
            axis.tick_params(axis="x", which="minor", labelbottom=False)
        else:
            axis.xaxis.set_major_formatter(scalar_formatter())

    strong = grouped("strong", lambda r: (workload(r), r["cpu_models"]))
    for index, group in enumerate(strong, 1):
        first = group[0]
        reference = serials.get(workload(first))
        clusters = defaultdict(list)
        for row in group:
            b = row["backend"]
            if b in BACKENDS[:-1]:
                # Use the measured one-node sweep and separate the same cores-per-node
                # multi-node series so alternate layouts never share a line.
                series = "1 node" if row["nodes"] == "1" else f"{int(row['ranks_per_node']) * int(row['threads'])} cores/node"
                signature = (b, series, row["threads"] if b == "hybrid" else "")
                clusters[signature].append(row)
        fig, axes = plt.subplots(1, 3, figsize=(14, 4.6), layout="constrained")
        for (b, series, threads), variants in clusters.items():
            variants.sort(key=lambda r: int(r["cores"]))
            cores = [int(r["cores"]) for r in variants]
            label = f"{LABELS[b]} · {series}" + (f" · {threads}t/rank" if threads else "")
            style = "-" if series == "1 node" else "--"
            axes[0].plot(cores, [runtime(r) for r in variants], label=label, color=COLORS[b], marker="o", ls=style)
            ratios = [speedup(r, reference) for r in variants]
            axes[1].plot(cores, ratios, color=COLORS[b], marker="o", ls=style)
            axes[2].plot(cores, [ratio / n if ratio is not None else None for n, ratio in zip(cores, ratios)],
                         color=COLORS[b], marker="o", ls=style)
        if reference and compatible_cpu(first, reference):
            counts = sorted({int(row["cores"]) for row in group if row["backend"] != "cuda"})
            axes[0].plot(counts, [runtime(reference) / n for n in counts], "k:", label="Ideal from Serial")
            axes[1].plot(counts, counts, "k:")
            axes[2].axhline(1, color="black", ls=":")
        for axis, label in zip(axes, ("Execution time (s)", "Speedup vs Serial (×)", "CPU parallel efficiency")):
            cpu_axis(axis, "Total requested CPU cores", label, [int(row["cores"]) for row in group])
        axes[0].set_yscale("log")
        axes[1].set_yscale("log")
        axes[1].yaxis.set_major_formatter(func_formatter(multiplier))
        axes[1].tick_params(axis="y", which="minor", labelleft=False)
        axes[0].legend(fontsize=7)
        save(fig, section, f"strong_scaling_{index}", f"Strong scaling and CPU efficiency · {work_label(first)}",
             f"CPU: {first['cpu_models'] or 'unknown'}. Dotted references show ideal scaling from the matching Serial run. Efficiency divides speedup by total requested CPU cores.")

    weak = defaultdict(list)
    for row in rows:
        if tagged(row, "weak") and row["backend"] in BACKENDS[:-1]:
            key = (row["phase"], row["case"], row["mode"], row["steps"], row["dt"], row["manual_particles"],
                   row["collisions_enabled"], row["output"], row["cpu_models"], row["backend"],
                   row["ranks_per_node"], row["threads"])
            weak[key].append(row)
    weak_groups = defaultdict(list)
    for key, variants in weak.items():
        weak_groups[key[:-3]].append(variants)
    for index, series in enumerate(weak_groups.values(), 1):
        first = series[0][0]
        fig, axes = plt.subplots(1, 2, figsize=(11, 4.6), layout="constrained")
        for variants in series:
            variants.sort(key=lambda r: int(r["cores"]))
            base = next((r for r in variants if r["nodes"] == "1"), None)
            b = variants[0]["backend"]
            label = f"{LABELS[b]} · {variants[0]['ranks_per_node']} ranks/node × {variants[0]['threads']} threads/rank"
            cores = [int(r["cores"]) for r in variants]
            axes[0].plot(cores, [runtime(r) for r in variants], color=COLORS[b], marker="o", label=label)
            if base and (pairs := number(base, "median_pair_evaluations")) and base["cpu_models"]:
                base_work = pairs / int(base["cores"])
                efficiency = [runtime(base) / runtime(r) * work / n / base_work if
                              (work := number(r, "median_pair_evaluations")) is not None else None
                              for r, n in zip(variants, cores)]
                axes[1].plot(cores, efficiency, color=COLORS[b], marker="o")
            for n, row in zip(cores, variants):
                axes[0].annotate(f"{row['generated_particles']} gen.", (n, runtime(row)),
                                 xytext=(0, 7 if b == "mpi" else -13), textcoords="offset points",
                                 ha="center", color=COLORS[b], fontsize=8)
        counts = [int(row["cores"]) for variants in series for row in variants]
        cpu_axis(axes[0], "Total requested CPU cores", "Execution time (s)", counts)
        cpu_axis(axes[1], "Total requested CPU cores", "Work-normalized efficiency", counts)
        axes[0].margins(y=.20)
        axes[0].legend(fontsize=8)
        axes[1].axhline(1, color="black", ls=":")
        save(fig, section, f"weak_scaling_{index}", f"Weak scaling · {first['case'].replace('_', ' ')}",
             "Efficiency is the one-node runtime divided by current runtime, multiplied by the ratio of current to reference logical pairs per core. Missing one-node references leave efficiency unavailable.")

    placement = grouped("placement", lambda r: (workload(r), r["cpu_models"], r["cores"]))
    for index, group in enumerate(placement, 1):
        fig, axis = plt.subplots(figsize=(8, 4.6), layout="constrained")
        variants = defaultdict(list)
        for row in group:
            if row["backend"] in BACKENDS[:-1]:
                variants[row["backend"], row["threads"]].append(row)
        for (b, threads), series in variants.items():
            series.sort(key=lambda r: int(r["nodes"]))
            axis.plot([int(r["nodes"]) for r in series], [runtime(r) for r in series],
                      color=COLORS[b], marker="o", label=f"{LABELS[b]} · {threads} threads/rank")
        cpu_axis(axis, "Nodes", "Execution time (s)", [int(row["nodes"]) for row in group])
        axis.legend()
        first = group[0]
        save(fig, section, f"node_distribution_{index}", f"Node distribution at {first['cores']} total CPU cores",
             f"{work_label(first)} on {first['cpu_models'] or 'unknown CPU hardware'}. Only node and rank placement vary within each fixed-core series.")

    io = grouped("io", lambda r: workload(r, include_output=False))
    for index, group in enumerate(io, 1):
        fig, axes = plt.subplots(1, 3, figsize=(12, 4.4), layout="constrained")
        outputs = ("none", "csv", "binary")
        series = defaultdict(lambda: defaultdict(list))
        for row in group:
            series[row["backend"], layout(row)][row["output"]].append(row)
        for axis, metric, label, factor in zip(
                axes, ("median_execution_s", "median_file_writing_s", "median_trajectory_bytes"),
                ("Execution time (s)", "Trajectory writing (s)", "Trajectory size (MiB)"), (1, 1, 2**20)):
            width = .76 / len(series)
            for i, ((b, geometry), variants) in enumerate(sorted(series.items())):
                heights = [number(variants[o][0], metric) if len(variants[o]) == 1 else None for o in outputs]
                axis.bar(np.arange(3) + (i - (len(series) - 1) / 2) * width,
                         [value / factor if value is not None else np.nan for value in heights],
                         width=width, color=COLORS[b], label=f"{LABELS[b]} · {'×'.join(geometry[:3])}")
            axis.set_xticks(range(3), ["No output", "CSV", "Binary"])
            axis.set_ylabel(label)
        handles, labels = axes[0].get_legend_handles_labels()
        axes[1].legend(handles, labels, fontsize=8, loc="upper right")
        first = group[0]
        frames = ", ".join(sorted({r["frames"] for r in group if r["output"] != "none"})) or "unavailable"
        save(fig, "Trajectory output", f"output_optimization_{index}", f"Trajectory output cost · {work_label(first)}",
             f"Jobs are grouped by scenario and layout. Output runs requested {frames} frames. Blank bars indicate unavailable measurements; no-output writing time and size may be zero.")


def campaign_report(directory, destination=None):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    import numpy as np
    from matplotlib.colors import TwoSlopeNorm
    from matplotlib.ticker import FuncFormatter, LogLocator, ScalarFormatter

    directory = directory.resolve()
    destination = destination or ROOT / "docs" / "benchmarks"
    all_rows = read_csv(directory / "summary.csv")
    measurements = read_csv(directory / "measurements.csv")
    manifest = json.loads((directory / "manifest.json").read_text(encoding="utf-8-sig"))
    jobs = {job["id"]: job for job in manifest["jobs"]}
    if len(jobs) != len(manifest["jobs"]) or len({row["id"] for row in all_rows}) != len(all_rows):
        raise ValueError("Duplicate job IDs in manifest or summary")
    reps = defaultdict(list)
    for row in measurements:
        if row["status"] == "completed":
            reps[row["id"]].append(row)
    rows = []
    rejected = 0
    for row in all_rows:
        if row["status"] != "completed":
            continue
        job = jobs.get(row["id"], {})
        samples = reps[row["id"]]
        times = [number(sample, "execution_s") for sample in samples]
        if (job.get("workload") != row["workload"] or len(samples) != 5 or
                {sample["repetition"] for sample in samples} != {"1", "2", "3", "4", "5"} or
                any(sample["workload"] != row["workload"] or sample["backend"] != row["backend"] or
                    layout(sample) != layout(row) for sample in samples) or
                not runtime(row) or not all(times) or
                not math.isclose(runtime(row), median(times), rel_tol=1e-9)):
            rejected += 1
            continue
        rows.append(row)
    if not rows:
        raise ValueError("No completed jobs with five consistent repetitions")
    groups = baseline_groups(rows)
    cohorts = matched_cohorts(groups)
    serials = {key: group["serial"][0] for key, group in groups.items() if len(group.get("serial", ())) == 1}
    modes = collision_modes(directory, manifest)
    destination.mkdir(parents=True, exist_ok=True)
    figures = destination / "figures"
    figures.mkdir(exist_ok=True)
    sections = defaultdict(list)
    table = []
    observations = []
    plt.rcParams.update({"font.size": 10, "axes.spines.top": False, "axes.spines.right": False,
                         "axes.titleweight": "bold", "axes.labelcolor": "#263549",
                         "text.color": "#233145", "axes.grid": True, "grid.alpha": .20,
                         "axes.axisbelow": True, "savefig.facecolor": "white"})

    def save(fig, section, stem, title, description):
        fig.suptitle(title, fontsize=15, fontweight="bold")
        fig.savefig(figures / (stem + ".png"), dpi=230, bbox_inches="tight")
        plt.close(fig)
        sections[section].append((stem, title, description))

    def boxes(axis, samples, logarithmic=False):
        present = [(backend, samples[backend]) for backend in BACKENDS if samples.get(backend)]
        if not present:
            axis.set_axis_off()
            return
        result = axis.boxplot([values for _, values in present], patch_artist=True, widths=.58,
                              medianprops={"color": "white", "linewidth": 1.6},
                              flierprops={"markersize": 3, "alpha": .50})
        axis.set_xticks(range(1, len(present) + 1), [LABELS[b] for b, _ in present])
        for patch, (backend, _) in zip(result["boxes"], present):
            patch.set_facecolor(COLORS[backend])
        axis.scatter(range(1, len(present) + 1), [median(values) for _, values in present],
                     marker="D", s=24, facecolors="white", edgecolors="#223146", linewidths=1, zorder=5)
        if logarithmic:
            axis.set_yscale("log")
            axis.yaxis.set_major_formatter(FuncFormatter(multiplier))
            axis.tick_params(axis="y", which="minor", labelleft=False)

    def work_label(row):
        generated = row["generated_particles"]
        initial = row["median_initial_particles"]
        size = f"{generated} gen. / {initial} total" if generated else f"{initial} total"
        return f'{row["case"].replace("_", " ")} · {size}'

    # Show every baseline workload, including partial groups and unpaired rows.
    ordered = sorted(groups.items(), key=lambda entry: (entry[0][1], int(entry[0][3] or 0), entry[0]))
    heatmap = [
        (work_label(next(iter(group.values()))[0]) + f" · {key[5]} steps",
         [speedup(group[b][0], serials.get(key)) if len(group.get(b, ())) == 1 else None for b in BACKENDS])
        for key, group in ordered
    ]
    bound = max([1, *(abs(math.log2(value)) for _, ratios in heatmap for value in ratios if value is not None)])
    heatmap_missing = 0
    for page, entries in enumerate(balanced_pages(heatmap, 24), 1):
        labels, values = zip(*entries)
        matrix = np.array(values, dtype=float)
        heatmap_missing += int(np.isnan(matrix).sum())
        logs = np.log2(matrix)
        fig, axis = plt.subplots(figsize=(11, max(3.5, 1.4 + .29 * len(labels))), layout="constrained")
        palette = plt.get_cmap("RdBu").copy()
        palette.set_bad("#edf0f4")
        image = axis.imshow(logs, aspect="auto", cmap=palette, norm=TwoSlopeNorm(0, -bound, bound))
        axis.grid(False)
        axis.set_xticks(range(len(BACKENDS)), [LABELS[b] for b in BACKENDS])
        axis.set_yticks(range(len(labels)), labels, fontsize=8)
        for i, row in enumerate(matrix):
            for j, ratio in enumerate(row):
                valid = np.isfinite(ratio)
                axis.text(j, i, f"{ratio:.2g}×" if valid else "—", ha="center", va="center", fontsize=8,
                          color="white" if valid and abs(logs[i, j]) > .58 * bound else "#233145")
        ticks = [n for n in range(math.ceil(-bound), math.floor(bound) + 1)]
        fig.colorbar(image, ax=axis, label="Speedup vs Serial (log color scale)", shrink=.8,
                     ticks=ticks, format=FuncFormatter(lambda n, _: multiplier(2.0**n)))
        save(fig, "Speedup heatmap", f"speedup_heatmap_{page}", f"Speedup by workload · page {page}",
             "Each row uses its own Serial median. A dash marks a missing, ambiguous, or CPU-incomparable result.")

    phase_labels = ("Gravity", "Collisions", "Integration", "Initialization", "Trajectory I/O", "Unattributed")
    phase_colors = ("#355bb0", "#c27427", "#007d89", "#8b5dad", "#83a957", "#b8c3cf")
    invalid_breakdowns = 0
    for index, (hardware, matched) in enumerate(sorted(cohorts.items()), 1):
        suffix = "" if index == 1 else f"_{index}"
        ratios = {b: [speedup(group[b], group["serial"]) for group in matched] for b in BACKENDS}
        means = {b: geometric_mean(ratios[b]) for b in BACKENDS}
        wins = Counter()
        for group in matched:
            fastest = min(runtime(group[b]) for b in BACKENDS)
            tied = [b for b in BACKENDS if runtime(group[b]) == fastest]
            for b in tied:
                wins[b] += 1 / len(tied)
        for b in BACKENDS:
            nodes, ranks, threads, cpu, gpu = hardware[BACKENDS.index(b)]
            table.append(f"| {index} | {LABELS[b]} | {nodes} × {ranks} × {threads} | {len(matched)} | "
                         f"{means[b]:.2f}× | {wins[b]:g} |")
        leader = max(means, key=means.get)
        winner = max(BACKENDS, key=wins.get)
        observations.append(f"- Cohort {index} contains {len(matched)} matched workloads. {LABELS[leader]} "
                            f"has the highest geometric mean speedup ({means[leader]:.2f}×), and "
                            f"{LABELS[winner]} has the largest fastest-run share ({wins[winner]:g} workload credits).")
        for stem, title, vals, label, description in (
            ("overall_speedup", "Geometric mean speedup", means, "Speedup vs Serial (×)",
             "Every workload has equal weight. All backends use the same matched workload set within a layout and hardware cohort."),
            ("backend_wins", "Which backend was fastest?", wins, "Workloads won (%)",
             "The lowest median execution time wins. Exact ties split a workload’s credit equally."),
        ):
            fig, axis = plt.subplots(figsize=(8, 4.5), layout="constrained")
            heights = [vals[b] if stem == "overall_speedup" else 100 * vals[b] / len(matched) for b in BACKENDS]
            bars = axis.bar([LABELS[b] for b in BACKENDS], heights, color=[COLORS[b] for b in BACKENDS])
            axis.bar_label(bars, fmt="%.2f" if stem == "overall_speedup" else "%.1f%%", padding=4)
            axis.set_ylim(0, max(heights) * 1.17)
            axis.set_ylabel(label)
            if stem == "overall_speedup":
                axis.axhline(1, color="#39485b", ls="--", lw=1)
            save(fig, "Aggregate backend performance", stem + suffix, f"{title} · {len(matched)} workloads", description)
        fig, axis = plt.subplots(figsize=(8, 4.5), layout="constrained")
        boxes(axis, ratios, logarithmic=True)
        axis.axhline(1, color="#39485b", ls="--", lw=1)
        axis.set_ylabel("Speedup vs Serial (×, log scale)")
        save(fig, "Aggregate backend performance", "speedup_distribution" + suffix, "Speedup across workloads",
             "Boxes show the middle 50%. Diamonds mark medians, including the Serial baseline. Whiskers extend to 1.5 times the interquartile range; dots are outliers.")

        fig, axes = plt.subplots(1, 2, figsize=(11, 4.6), layout="constrained")
        for axis, metric, title in zip(axes, ("median_execution_s", "median_gravity_s"),
                                       ("End-to-end execution", "Measured gravity phase")):
            by_size = defaultdict(list)
            for group in matched:
                size = group["serial"]["generated_particles"]
                values = {b: speedup(group[b], group["serial"], metric) for b in BACKENDS}
                if size and all(value is not None for value in values.values()):
                    by_size[int(size)].append(values)
            ticks = sorted(by_size)
            if ticks:
                for b in BACKENDS:
                    axis.plot(ticks, [geometric_mean([v[b] for v in by_size[n]]) for n in ticks],
                              color=COLORS[b], marker="o", label=LABELS[b])
                if len(ticks) <= 10:
                    axis.set_xticks(ticks, [f"{n:,}\n(n={len(by_size[n])})" for n in ticks])
            else:
                axis.text(.5, .5, "No comparable timings", ha="center", transform=axis.transAxes)
            axis.axhline(1, color="#223146", ls=":", zorder=0)
            axis.set(title=title, xlabel="Generated particles (matched workloads)", ylabel="Speedup vs Serial", yscale="log")
            lower, upper = axis.get_ylim()
            if upper / lower < 100:
                axis.yaxis.set_major_locator(LogLocator(base=10, subs=(1, 2, 5)))
            axis.yaxis.set_major_formatter(FuncFormatter(multiplier))
            axis.tick_params(axis="y", which="minor", labelleft=False)
        if axes[0].get_legend_handles_labels()[0]:
            axes[0].legend(ncol=2, fontsize=8)
        save(fig, "Aggregate backend performance", "speedup_by_particles" + suffix, "Speedup by generated particle count",
             "Each point is the geometric mean of workload-level ratios. The right panel uses each workload’s own Serial gravity timing. The measured phase can include transfers, reductions, and MPI communication, so it is not GPU kernel-only time.")

        gravity = {b: [] for b in BACKENDS}
        for group in matched:
            values = {b: speedup(group[b], group["serial"], "median_gravity_s") for b in BACKENDS}
            if all(value is not None for value in values.values()):
                for b in BACKENDS:
                    gravity[b].append(values[b])
        if gravity["serial"]:
            fig, axis = plt.subplots(figsize=(8, 4.5), layout="constrained")
            boxes(axis, gravity, logarithmic=True)
            axis.axhline(1, color="#39485b", ls="--", lw=1, zorder=0)
            axis.set_ylabel("Gravity phase speedup vs Serial")
            save(fig, "Aggregate backend performance", "gravity_speedup" + suffix,
                 f"Gravity speedup across {len(gravity['serial'])} matched workloads",
                 "Includes generated, preset, and custom workloads with positive gravity timings for every backend. Diamonds show medians. Values are relative to each workload’s Serial gravity phase.")

        fig, axis = plt.subplots(figsize=(9, 4.7), layout="constrained")
        plotted_sizes = set()
        for b in BACKENDS:
            samples = defaultdict(list)
            for group in matched:
                row = group[b]
                if row["generated_particles"]:
                    scenario = tuple(row[key] for key in ("phase", "case", "mode", "manual_particles",
                                                           "steps", "dt", "collisions_enabled"))
                    samples[scenario, int(row["generated_particles"])].append(runtime(row))
            sizes = sorted({n for _, n in samples})
            common_cases = set.intersection(*({case for case, count in samples if count == n} for n in sizes)) if sizes else set()
            for case in sorted(common_cases):
                axis.plot(sizes, [median(samples[case, n]) for n in sizes], color=COLORS[b], alpha=.18, lw=1)
            if common_cases:
                plotted_sizes.update(sizes)
                axis.plot(sizes, [geometric_mean([median(samples[c, n]) for c in common_cases]) for n in sizes],
                          color=COLORS[b], marker="o", label=LABELS[b])
        axis.set(xscale="log", yscale="log", xlabel="Generated particles (manual particles excluded)", ylabel="Execution time (s)")
        if axis.get_legend_handles_labels()[0]:
            if len(plotted_sizes) <= 10:
                ticks = sorted(plotted_sizes)
                axis.set_xticks(ticks, [str(size) for size in ticks])
                axis.tick_params(axis="x", which="minor", labelbottom=False)
            axis.legend(ncol=3)
            save(fig, "Runtime and computation", "runtime_vs_particles" + suffix, "Runtime as generated particle count increases",
                 "Thin lines follow individual scenarios. Bold lines are geometric means of the same scenarios at every plotted size. Fixed-size presets and custom workloads remain in the aggregate and heatmap.")
        else:
            plt.close(fig)

        shares = []
        for b in BACKENDS:
            per_job = []
            for group in matched:
                valid = [parts for rep in reps[group[b]["id"]] if (parts := timing_parts(rep)) is not None]
                if len(valid) == 5:
                    per_job.append(np.mean(valid, axis=0))
                else:
                    invalid_breakdowns += 1
            shares.append(np.mean(per_job, axis=0) if per_job else np.full(6, np.nan))
        fig, axis = plt.subplots(figsize=(9, 4.5), layout="constrained")
        left = np.zeros(len(BACKENDS))
        for label, color, values in zip(phase_labels, phase_colors, np.array(shares).T * 100):
            axis.barh([LABELS[b] for b in BACKENDS], values, left=left, color=color, label=label)
            left += values
        axis.set(xlim=(0, 100), xlabel="Mean share of execution time (%)")
        axis.invert_yaxis()
        axis.legend(ncol=3, loc="upper center", bbox_to_anchor=(.5, -.14))
        save(fig, "Runtime and computation", "computation_breakdown" + suffix, "Where execution time goes",
             "Shares are calculated per repetition and averaged per job, then across matched workloads. Unattributed is the residual after named phases. MPI timers are excluded from the stack because they overlap other phases.")

        collision = defaultdict(lambda: defaultdict(list))
        for group in matched:
            for b, row in group.items():
                mode = ("Disabled" if row["collisions_enabled"].lower() == "false"
                        else modes.get(row["case"], "Enabled").capitalize())
                collision[mode][b].append(speedup(row, group["serial"]))
        if collision:
            fig, axes = plt.subplots(1, len(collision), figsize=(3.35 * len(collision), 4.6), squeeze=False,
                                     sharey=True, layout="constrained")
            for axis, (mode, samples) in zip(axes[0], sorted(collision.items())):
                boxes(axis, samples, logarithmic=True)
                axis.axhline(1, color="#39485b", ls="--", lw=1)
                axis.set_title(f"{mode} · {len(samples['serial'])} workloads")
                axis.tick_params(axis="x", rotation=35, labelsize=8)
            axes[0, 0].set_ylabel("Speedup vs own Serial baseline (×)")
            save(fig, "Runtime and computation", "collision_impact" + suffix, "Performance across collision settings",
                 "Descriptive strata of workload-level speedups. Cases may also differ in initial conditions, duration, or particle evolution. Differences between strata do not isolate the effect of collisions.")

        fig, axes = plt.subplots(2, 2, figsize=(10, 7), layout="constrained")
        for axis, metric, label in zip(axes.flat, ("cpu_core_hours", "gpu_hours", "estimated_service_units", "throughput"),
                                      ("Allocated CPU core-hours", "Allocated GPU-hours", "Estimated service units",
                                       "Completed repetitions per estimated SU")):
            samples = defaultdict(list)
            for group in matched:
                for b, row in group.items():
                    value = number(row, metric)
                    if metric == "throughput" and number(row, "estimated_service_units"):
                        value = len(reps[row["id"]]) / number(row, "estimated_service_units")
                    if value is not None:
                        samples[b].append(value)
            boxes(axis, samples)
            axis.set_ylabel(label)
        save(fig, "Resources and variability", "resource_efficiency" + suffix, "Resource use and throughput per allocation",
             "Each observation is one Slurm job covering five repetitions. Allocation time includes job overhead. Service units are estimates from the supplied report; CPU and GPU hours use separate units.")

    variability = defaultdict(list)
    for row in rows:
        times = sorted(number(rep, "execution_s") for rep in reps[row["id"]])
        if row["backend"] in BACKENDS:
            variability[row["backend"]].append(100 * (times[3] - times[1]) / median(times))
    fig, axis = plt.subplots(figsize=(8, 4.6), layout="constrained")
    boxes(axis, variability)
    axis.set_ylabel("Within-job IQR / median (%)")
    save(fig, "Resources and variability", "runtime_variability", "Runtime variability over five repetitions",
         "Each observation is one job. The interquartile range is the fourth minus the second ordered runtime. Boxes summarize that fraction across all completed jobs, including scaling and I/O trials.")
    if variability:
        observations.append("- Median within-job relative IQR by backend: " +
                            ", ".join(f"{LABELS[b]} {median(v):.2f}%" for b, v in variability.items()) + ".")
    for row in rows:
        if not tagged(row, "io") or row["output"] != "csv":
            continue
        alternatives = [other for other in rows if tagged(other, "io") and other["output"] == "binary" and
                        workload(other, False) == workload(row, False) and layout(other) == layout(row) and
                        other["backend"] == row["backend"] and other["frames"] == row["frames"]]
        if len(alternatives) == 1:
            csv_bytes = number(row, "median_trajectory_bytes")
            binary_bytes = number(alternatives[0], "median_trajectory_bytes")
            if csv_bytes and binary_bytes is not None:
                observations.append(f"- {LABELS[row['backend']]} output for {work_label(row)} used "
                                    f"{100 * binary_bytes / csv_bytes:.1f}% as many bytes in binary as in CSV "
                                    f"at the same {row['frames']}-frame cadence.")

    matched_ids = {row["id"] for cohort in cohorts.values() for group in cohort for row in group.values()}
    su_field = "estimated_service_units"
    resource_totals = []
    fig, axis = plt.subplots(figsize=(9, 4.6), layout="constrained")
    for index, b in enumerate(BACKENDS):
        campaign = [row for row in all_rows if row["backend"] == b]
        baseline = [row for row in campaign if row["id"] in matched_ids]
        core = [measured_total(group, su_field) for group in (baseline, campaign)]
        cells = [f"{total:,.2f} ({seen}/{len(group)} jobs)" if total is not None else f"unavailable (0/{len(group)} jobs)"
                 for group, (total, seen) in zip((baseline, campaign), core)]
        resource_totals.append(f"| {LABELS[b]} | {' | '.join(cells)} |")
        for kind, (total, _) in enumerate(core):
            if total is not None:
                bar = axis.bar(index + (kind - .5) * .34, total, width=.32,
                               color=COLORS[b], alpha=.40 if kind == 0 else 1)
                axis.bar_label(bar, fmt="%.0f", padding=3, fontsize=8)
    axis.set_xticks(range(len(BACKENDS)), [LABELS[b] for b in BACKENDS])
    axis.set_ylabel("Sum of estimated service units")
    axis.margins(y=.15)
    from matplotlib.patches import Patch
    axis.legend(handles=[Patch(facecolor="#526174", alpha=.40, label="Matched baseline jobs"),
                         Patch(facecolor="#526174", label="Entire campaign")])
    save(fig, "Resources and variability", "total_service_units", "Total estimated service units by backend",
         "The matched baseline uses equivalent workloads across all five backends. Entire campaign includes every recorded allocation with an estimate, including scaling and I/O jobs. Counts and missing accounting are shown in the table.")

    scaling_figures(rows, serials, plt, save, work_label, ScalarFormatter, FuncFormatter, np)
    counts = Counter(row["status"] for row in all_rows)
    sizes = sorted({int(row["generated_particles"]) for group in groups.values() for variants in group.values()
                    for row in variants if row["generated_particles"]})
    lines = [
        "# NBodySim benchmark campaign", "",
        f"Analyzed **{len(rows)}** jobs and **{sum(len(reps[row['id']]) for row in rows)}** timed repetitions "
        f"from **{len(jobs)}** planned jobs. Baseline coverage is **{len(groups)}** workloads across "
        f"**{len({row['case'] for row in rows})}** simulation scenarios.", "",
        "## Methodology and hardware", "",
        f"- CPU models: {model_list(rows, 'cpu_models')}.",
        f"- GPU models: {model_list(rows, 'gpu_models')}.",
        f"- Phases: {model_list(rows, 'phase')}. Partitions: {model_list(rows, 'partition')}. "
        f"MPI plugin: `{manifest.get('mpi_plugin', 'unavailable')}`.",
        f"- Baseline generated counts: {', '.join(map(str, sizes)) or 'none'}. Total initial count includes "
        "manual bodies. Preset and custom cases without a generated count retain their original count.",
        f"- Timed steps: {', '.join(map(str, sorted({int(row['steps']) for row in rows})))}. "
        f"Time steps: {model_list(rows, 'dt')}.",
        f"- Simulator SHA-256: `{manifest.get('binary_sha256', 'unavailable')}`.",
        "- A workload is keyed by its effective configuration hash, phase, scenario, counts, steps, "
        "time step, collision flag, and output policy. CPU speedups additionally require a matching "
        "CPU model. CUDA speedup uses the CPU Serial baseline and never contributes to CPU efficiency.",
        "- Aggregate comparisons include one baseline layout per backend per workload and split by "
        "layout and recorded hardware. Strong, weak, placement, and I/O variants do not add aggregate weight.",
        "", "## Summary", "",
        "| Cohort | Backend | Nodes × ranks/node × threads/rank | Matched workloads | Geometric mean speedup | Fastest credits |",
        "| ---: | --- | --- | ---: | ---: | ---: |", *table, "", *observations, "",
        "### Estimated service unit totals", "",
        "| Backend | Matched baseline | Entire campaign |", "| --- | ---: | ---: |", *resource_totals, "",
        "## Coverage and limitations", "",
        f"- Summary states: {', '.join(f'{state} {count}' for state, count in sorted(counts.items()))}. "
        f"Missing summary jobs: {len(set(jobs) - {row['id'] for row in all_rows})}. "
        f"Completed rows rejected by consistency checks: {rejected}.",
        f"- Matched workload coverage: {sum(map(len, cohorts.values()))}/{len(groups)}. "
        f"Unavailable or incomparable heatmap cells: {heatmap_missing}. Timing breakdown exclusions: {invalid_breakdowns}.",
        "- Comparisons describe the recorded node layouts and GPU model. CPU and GPU accelerator throughput "
        "are not normalized to a common core count. Job-level measurements do not establish causal effects.",
        ("- Collision modes were read from a SHA-256-matched source configuration." if modes else
         "- Collision modes were unavailable from a SHA-256-matched source. Collision plots use enabled/disabled flags."),
        "- Slurm accounting and named timing phases are shown only where available. Named phases do not "
        "identify GPU kernel-only time or the cause of any unattributed time.",
    ]
    expected_sections = ("Speedup heatmap", "Aggregate backend performance", "Runtime and computation",
                         "CPU scaling and placement", "Trajectory output", "Resources and variability")
    for section in expected_sections:
        lines += ["", f"## {section}", ""]
        if not sections[section]:
            lines.append("No comparable completed measurements are available.")
        for stem, title, description in sections[section]:
            lines += [f"![{title}](figures/{stem}.png)", "", description, ""]
    lines += ["## Reproduce the report", "", "From the repository root with the three campaign files present:", "",
              "```bash", "python -m pip install matplotlib", "python scripts/discovery/benchmark_plots.py . --all",
              "```", "", "Pass a different campaign directory or `--out` to write a separate report.", ""]
    (destination / "README.md").write_text("\n".join(lines), encoding="utf-8")
    print(destination / "README.md")
