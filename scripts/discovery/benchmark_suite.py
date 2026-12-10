"""Plan and submit NBodySim experiments using the existing Discovery runner."""

import argparse
from contextlib import contextmanager
from dataclasses import dataclass
from fnmatch import fnmatchcase
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
DEFAULT_SIZES = (100, 500, 1000)
SCALE = (1, 2, 4, 8, 16)
REPETITIONS = 5
NAME = re.compile(r"[A-Za-z0-9_-]+")


def clean(line):
    return re.split(r"[#;]", line, maxsplit=1)[0].strip()


@dataclass
class Case:
    lines: list

    def __post_init__(self):
        self.settings = {}
        for line in self.lines[1:]:
            item = clean(line)
            if item.startswith("["):
                break
            if "=" in item:
                key, value = map(str.strip, item.split("=", 1))
                self.settings[key.replace("-", "_")] = value
        self.name = self.settings.get("name", "")
        if not NAME.fullmatch(self.name):
            raise ValueError(f"Invalid simulation name: {self.name!r}")
        self.mode = self.settings.get("mode", "two-body")
        self.manual = sum(clean(line) == "[particle]" for line in self.lines)

    def render(self, **changes):
        # Edit only the simulation header. Particle and visualization blocks are opaque.
        lines = self.lines.copy()
        end = next((i for i in range(1, len(lines)) if clean(lines[i]).startswith("[")), len(lines))
        header = []
        for line in lines[1:end]:
            key = clean(line).split("=", 1)[0].strip().replace("-", "_")
            if key not in changes:
                header.append(line)
            elif changes[key] is not None:
                header.append(f"{key} = {changes.pop(key)}\n")
        header.extend(f"{key} = {value}\n" for key, value in changes.items() if value is not None)
        return "".join([lines[0], *header, *lines[end:]]).rstrip() + "\n\n"

    @property
    def steps(self):
        if "steps" in self.settings:
            return int(self.settings["steps"])
        ratio = float(self.settings["duration"]) / float(self.settings.get("dt", "0.001"))
        nearest = round(ratio)
        if nearest >= 1 and abs(ratio - nearest) <= 4 * sys.float_info.epsilon * ratio:
            return nearest
        return math.ceil(ratio)


def read_cases(path):
    lines = [line + "\n" for line in path.read_text(encoding="utf-8-sig").splitlines()]
    starts = [i for i, line in enumerate(lines) if clean(line) == "[simulation]"]
    if not starts or any(clean(line) for line in lines[:starts[0]]):
        raise ValueError("Expected a batch file with [simulation] sections")
    cases = [Case(lines[a:b]) for a, b in zip(starts, starts[1:] + [len(lines)])]
    if len({case.name.lower() for case in cases}) != len(cases):
        raise ValueError("Simulation names must be unique")
    return "".join(lines[:starts[0]]), cases


def generate_configs(directory, preamble, cases, sizes):
    for size in sizes:
        entries = (case.render(particles=size) if case.mode == "random" else "".join(case.lines)
                   for case in cases)
        (directory / f"benchmark_{size}.txt").write_bytes((preamble + "".join(entries)).encode("utf-8"))


def weak_particles(base, workers, base_workers):
    # Compare n(n-1) to the exact scaled pair target, without rounding to float.
    target = base * (base - 1) * workers
    lower = max(2, (1 + math.isqrt(1 + 4 * (target // base_workers))) // 2)
    return min((lower, lower + 1), key=lambda n: abs(n * (n - 1) * base_workers - target))


def frame_count(steps, interval):
    return 1 + (steps + interval - 1) // interval


def make_plan(args, cases, directory):
    jobs = {}
    cases_by_name = {case.name: case for case in cases}
    for name in args.case or []:
        if name not in cases_by_name:
            raise ValueError(f"Unknown simulation: {name}")
    if args.case:
        selected = {name: args.sizes for name in args.case}
    elif args.phase == "test":
        selected = {args.scaling_case: args.sizes}
        selected.setdefault("bang_merge", [args.scaling_size])
        custom = next((case.name for case in cases if case.mode == "custom"), None)
        if custom:
            selected[custom] = args.sizes
        selected = {name: sizes for name, sizes in selected.items() if name in cases_by_name}
        if not selected:
            raise ValueError("No default preliminary cases in this file. Select cases with --case.")
    else:
        selected = {case.name: args.sizes for case in cases}
    if args.scaling_case in selected:
        selected[args.scaling_case] = sorted({*selected[args.scaling_case], args.scaling_size})

    def add(case, generated, layout, experiment, output="none"):
        backend, nodes, ranks_per_node, threads = layout
        ranks = nodes * ranks_per_node
        cores = ranks * threads
        size_label = str(generated) if generated is not None else "original"
        job_id = f"{case.name}.{size_label}.{backend}.n{nodes}.r{ranks_per_node}.t{threads}.{output}"
        if job_id in jobs:
            if experiment not in jobs[job_id]["experiments"]:
                jobs[job_id]["experiments"].append(experiment)
            return
        full_steps = case.steps
        steps = 100 if args.phase == "test" else full_steps
        changes = {"duration": None, "steps": steps} if args.phase == "test" else {}
        if generated is not None:
            changes["particles"] = generated
        interval = int(case.settings.get("output_interval", "10"))
        full_interval = interval
        if output != "none":
            interval = max(interval, math.ceil(steps / (args.io_max_frames - 1)))
            full_interval = max(full_interval, math.ceil(full_steps / (args.io_max_frames - 1)))
            changes.update(output_format=output, output_interval=interval)
        config = case.render(**changes)
        workload = hashlib.sha256(config.encode("utf-8")).hexdigest()
        config_path = directory / "cases" / f"{workload}.ini"
        if not config_path.exists():
            config_path.write_bytes(config.encode("utf-8"))
        skip = []
        if nodes > (args.max_nodes or (2 if args.phase == "test" else 16)):
            skip.append("node limit")
        if ranks_per_node * threads > args.max_cores_per_node:
            skip.append("cores-per-node limit")
        if any(fnmatchcase(job_id, pattern) for pattern in args.exclude):
            skip.append("excluded")
        partition = args.gpu_partition if backend == "cuda" else args.cpu_partition
        time = args.gpu_time if backend == "cuda" else args.cpu_time
        jobs[job_id] = {
            "id": job_id, "phase": args.phase, "case": case.name, "mode": case.mode,
            "generated_particles": generated, "manual_particles": case.manual,
            "steps": steps, "full_steps": full_steps, "dt": case.settings.get("dt", "0.001"),
            "collisions_enabled": case.settings.get("collisions", "false") == "true",
            "frames": frame_count(steps, interval) if output != "none" else 0,
            "full_frames": frame_count(full_steps, full_interval) if output != "none" else 0,
            "output": output, "backend": backend, "nodes": nodes, "ranks_per_node": ranks_per_node,
            "ranks": ranks, "threads": threads, "cores": cores, "gpus": int(backend == "cuda"),
            "experiments": [experiment], "partition": partition, "time_limit": time,
            "memory_gib_per_node": args.mem_gib, "workload": workload,
            "config": str(config_path.relative_to(directory)),
            "submit_status": "skipped" if skip else "planned", "reason": "; ".join(skip),
        }

    serial = ("serial", 1, 1, 1)
    cuda = ("cuda", 1, 1, 1)
    mpi_one = ("mpi", 1, args.mpi_ranks_per_node, 1)
    hybrid_one = ("hybrid", 1, args.hybrid_ranks_per_node, args.hybrid_threads)
    for name, sizes in selected.items():
        case = cases_by_name[name]
        for size in sizes if case.mode == "random" else (None,):
            for layout in (serial, ("openmp", 1, 1, 4), mpi_one, hybrid_one, cuda):
                add(case, size, layout, "backends")

    if args.scaling_case in selected and args.scaling_size in selected[args.scaling_case]:
        case = cases_by_name[args.scaling_case]
        size = args.scaling_size if case.mode == "random" else None
        add(case, size, serial, "strong")
        for cores in SCALE:
            add(case, size, ("openmp", 1, 1, cores), "strong")
            add(case, size, ("mpi", 1, cores, 1), "strong")
            if cores >= 2:
                add(case, size, ("hybrid", 1, cores // 2, 2), "strong")
        for family in (mpi_one, hybrid_one):
            backend, _, ranks_per_node, threads = family
            base_workers = ranks_per_node * threads
            for nodes in SCALE:
                layout = (backend, nodes, ranks_per_node, threads)
                add(case, size, layout, "strong")
                if (case.mode == "random" and size > 1 and not case.manual and
                        case.settings.get("collisions", "false") == "false"):
                    add(case, weak_particles(size, nodes * base_workers, base_workers), layout, "weak")
                if 16 % (nodes * threads) == 0:
                    add(case, size, (backend, nodes, 16 // (nodes * threads), threads), "placement")
        for layout in (serial, cuda):
            for output in ("none", "csv", "binary"):
                add(case, size, layout, "io", output)
    return list(jobs.values())


def write_manifest(directory, manifest):
    temporary = directory / "manifest.tmp"
    temporary.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    temporary.replace(directory / "manifest.json")


def load_manifest(directory):
    return json.loads((directory / "manifest.json").read_text(encoding="utf-8"))


@contextmanager
def submit_lock(directory):
    lock = directory / ".submitting"
    try:
        lock.mkdir()
    except FileExistsError as error:
        raise ValueError(f"Submission is already active or was interrupted: {lock}") from error
    try:
        yield
    finally:
        lock.rmdir()


def submit(directory, limit):
    with submit_lock(directory):
        manifest = load_manifest(directory)
        planned = [job for job in manifest["jobs"] if job["submit_status"] == "planned"]
        if not planned:
            print("No planned jobs remain.")
            return
        if not shutil.which("sbatch"):
            raise ValueError("sbatch is unavailable. Submit from a Discovery login shell.")
        binary = directory / "bin" / "nbody_sim"
        if not binary.exists():
            source = Path(manifest["build_dir"])
            if not (source / "nbody_sim").is_file():
                raise ValueError(f"Simulator build not found: {source / 'nbody_sim'}")
            binary.parent.mkdir(exist_ok=True)
            staged = binary.with_suffix(".tmp")
            shutil.copy2(source / binary.name, staged)
            staged.replace(binary)
            if (source / "build-environment.txt").is_file():
                shutil.copy2(source / "build-environment.txt", binary.parent)
        digest = hashlib.sha256(binary.read_bytes()).hexdigest()
        if manifest.get("binary_sha256", digest) != digest:
            raise ValueError("The campaign simulator snapshot changed")
        manifest["binary_sha256"] = digest
        failures = 0
        for job in planned[:limit]:
            job["submit_status"] = "submitting"
            write_manifest(directory, manifest)
            # Keep ambient SBATCH options from silently extending a planned allocation.
            inherited = {key: value for key, value in os.environ.items() if not key.startswith("SBATCH_")}
            env = dict(inherited, LC_ALL="C", NBODY_BUILD_DIR=str(binary.parent),
                       NBODY_RESULTS_DIR=str(directory / "jobs"), NBODY_MPI_PLUGIN=manifest["mpi_plugin"],
                       NBODY_GPU_TYPE="a100", NBODY_BENCHMARK="1", NBODY_REPETITIONS=str(REPETITIONS),
                       NBODY_TRAJECTORY=str(int(job["output"] != "none")),
                       NBODY_BENCHMARK_TRAJECTORY=str(int(job["output"] != "none")),
                       NBODY_CASE="", NBODY_SCALING="fixed", NBODY_BASE_WORKERS="1")
            command = [
                "bash", str(HERE / "submit.sh"), job["backend"], str(job["nodes"]),
                str(job["ranks"]), str(job["threads"]), str(directory / job["config"]),
                f"--account={manifest['account']}", f"--partition={job['partition']}",
                f"--time={job['time_limit']}", f"--mem={job['memory_gib_per_node']}G",
            ]
            if job["backend"] != "cuda" and manifest["cpu_constraint"]:
                command.append(f"--constraint={manifest['cpu_constraint']}")
            try:
                result = subprocess.run(command, env=env, capture_output=True, text=True, check=False)
            except OSError as error:
                job.update(submit_status="submit_failed", reason=str(error))
            else:
                match = re.fullmatch(r"Job (\d+)(?:;[^\n]+)?\nResults ([^\n]+)\n?", result.stdout)
                if result.returncode == 0 and match:
                    job.update(submit_status="submitted", slurm_id=match[1],
                               job_dir=str(Path(match[2]).relative_to(directory)))
                    print(f"{job['id']} -> {job['slurm_id']}", flush=True)
                else:
                    status = "submit_failed" if result.returncode else "submission_unknown"
                    job.update(submit_status=status, reason=(result.stderr or result.stdout).strip())
            write_manifest(directory, manifest)
            if job["submit_status"] != "submitted":
                failures += 1
                print(f"{job['id']}: {job['reason']}", file=sys.stderr)
        if failures:
            raise ValueError(f"{failures} submissions need review in manifest.json")


def positive(value):
    result = int(value)
    if result < 1:
        raise argparse.ArgumentTypeError("must be positive")
    return result


def plan(args):
    if args.io_max_frames < 2 or args.hybrid_threads < 2:
        raise ValueError("Use at least two I/O frames and two threads per Hybrid rank")
    preamble, cases = read_cases(args.source)
    args.sizes = sorted(set(args.sizes))
    if args.scaling_size is None:
        args.scaling_size = args.sizes[-1]
    if args.directory:
        directory = args.directory.resolve()
        directory.mkdir(parents=True)
    else:
        root = REPO / "build" / "discovery-benchmarks"
        root.mkdir(parents=True, exist_ok=True)
        directory = Path(tempfile.mkdtemp(prefix=f"{args.phase}-", dir=root))
    (directory / "cases").mkdir()
    generate_configs(directory, preamble, cases, sorted({*args.sizes, args.scaling_size}))
    jobs = make_plan(args, cases, directory)
    write_manifest(directory, {
        "phase": args.phase, "build_dir": str(args.build_dir.resolve()), "account": args.account,
        "mpi_plugin": args.mpi_plugin, "cpu_constraint": args.cpu_constraint,
        "source_sha256": hashlib.sha256(args.source.read_bytes()).hexdigest(), "jobs": jobs,
    })
    runnable = sum(job["submit_status"] == "planned" for job in jobs)
    print(f"Results: {directory}\nPlanned: {runnable} jobs × {REPETITIONS} repetitions; "
          f"skipped: {len(jobs) - runnable}", flush=True)
    if args.submit:
        submit(directory, args.limit)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    subcommands = parser.add_subparsers(dest="command", required=True)
    generate = subcommands.add_parser("plan", help="generate configs and a new job plan")
    generate.add_argument("--phase", choices=("test", "full"), required=True)
    generate.add_argument("--directory", type=Path, help="new results directory")
    generate.add_argument("--source", type=Path, default=REPO / "simulations.txt")
    generate.add_argument("--build-dir", type=Path, default=REPO / "build" / "discovery-cuda")
    generate.add_argument("--account", default="anakano_429")
    generate.add_argument("--cpu-partition", default="main")
    generate.add_argument("--gpu-partition", default="gpu")
    generate.add_argument("--cpu-constraint")
    generate.add_argument("--cpu-time", default="00:30:00")
    generate.add_argument("--gpu-time", default="00:30:00")
    generate.add_argument("--mem-gib", type=positive, default=4, help="memory per node")
    generate.add_argument("--mpi-plugin", default="pmix_v5")
    generate.add_argument("--sizes", type=positive, nargs="+", default=DEFAULT_SIZES,
                          help="generated particle counts (default: 100 500 1000)")
    generate.add_argument("--case", action="append", help="simulation name, repeatable")
    generate.add_argument("--scaling-case", default="bang_medium")
    generate.add_argument("--scaling-size", type=positive, help="generated count for scaling (default: largest --sizes value)")
    generate.add_argument("--mpi-ranks-per-node", type=positive, default=4)
    generate.add_argument("--hybrid-ranks-per-node", type=positive, default=2)
    generate.add_argument("--hybrid-threads", type=positive, default=2)
    generate.add_argument("--max-nodes", type=positive)
    generate.add_argument("--max-cores-per-node", type=positive, default=16)
    generate.add_argument("--io-max-frames", type=positive, default=101)
    generate.add_argument("--exclude", action="append", default=[], help="glob matching job IDs, repeatable")
    generate.add_argument("--submit", action="store_true")
    generate.add_argument("--limit", type=positive, help="submit at most this many jobs in this invocation")
    launch = subcommands.add_parser("submit", help="submit the remaining jobs in an existing plan")
    launch.add_argument("directory", type=Path)
    launch.add_argument("--limit", type=positive)
    args = parser.parse_args()
    try:
        if args.command == "plan":
            plan(args)
        else:
            submit(args.directory.resolve(), args.limit)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
