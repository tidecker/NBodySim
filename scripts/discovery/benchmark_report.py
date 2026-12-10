"""Consolidate benchmark repetitions and Slurm accounting for one campaign."""

import argparse
import csv
import hashlib
import io
import math
from pathlib import Path
import re
from statistics import median
import subprocess
import sys

from benchmark_suite import REPETITIONS, load_manifest


ACCOUNT_FIELDS = ("JobIDRaw", "State", "ExitCode", "ElapsedRaw", "AllocCPUS", "NNodes", "NTasks",
                  "AllocTRES", "TotalCPU", "MaxRSS", "NodeList")
TIMINGS = ("execution_s", "simulation_s", "gravity_s", "collision_processing_s", "file_writing_s",
           "initialization_s", "integration_s", "mpi_communication_s", "mpi_synchronization_s")
COUNTERS = ("initial_particles", "final_particles", "pair_evaluations", "collisions", "merges",
            "collision_checks", "actual_threads", "mpi_processes", "total_workers", "peak_process_memory_bytes",
            "trajectory_bytes")
JOB_FIELDS = ("id", "phase", "case", "mode", "backend", "generated_particles", "manual_particles", "steps",
              "full_steps", "dt", "collisions_enabled", "frames", "full_frames", "output", "nodes", "ranks",
              "ranks_per_node", "threads", "cores", "gpus", "experiments", "partition", "time_limit",
              "memory_gib_per_node", "workload", "slurm_id", "job_dir", "submit_status")
RESOURCE_FIELDS = ("slurm_state", "slurm_exit_code", "slurm_elapsed_s", "alloc_cpus", "alloc_nodes",
                   "alloc_tasks", "alloc_tres", "slurm_total_cpu", "max_task_rss_mib", "slurm_nodelist",
                   "cpu_core_hours", "gpu_hours", "billing_tres_hours", "estimated_service_units")
HARDWARE_FIELDS = ("attempt", "hardware_log", "cpu_models", "gpu_models")
COMPARISON_FIELDS = ("serial_speedup", "cuda_speedup", "serial_cpu_models", "cpu_efficiency",
                     "weak_pairs_per_core", "weak_efficiency", "projected_full_execution_s",
                     "projected_full_job_s", "projected_full_service_units", "projected_over_time_limit")


def write_csv(path, fields, rows):
    temporary = path.with_suffix(".tmp")
    with temporary.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fields, extrasaction="ignore")
        writer.writeheader()
        writer.writerows(rows)
    temporary.replace(path)


def collect_accounting(directory, jobs, offline):
    path = directory / "sacct.txt"
    ids = sorted({job["slurm_id"] for job in jobs if job.get("slurm_id")})
    saved = path.read_text(encoding="utf-8").splitlines() if path.exists() else []
    if not offline and ids:
        output = []
        try:
            # Chunk requests to bound argument length and scheduler lookups.
            for start in range(0, len(ids), 100):
                result = subprocess.run(
                    ["sacct", "-n", "-P", "-j", ",".join(ids[start:start + 100]),
                     "--format=" + ",".join(field + {"State": "%40", "AllocTRES": "%240",
                                                    "NodeList": "%500"}.get(field, "")
                                            for field in ACCOUNT_FIELDS)],
                    capture_output=True, text=True, check=True)
                output.append(result.stdout)
        except (OSError, subprocess.CalledProcessError) as error:
            print(f"Slurm accounting unavailable. Using saved records if present: {error}", file=sys.stderr)
        else:
            fresh = "".join(output).splitlines()
            refreshed_ids = {line.split("|", 1)[0].split(".", 1)[0] for line in fresh}
            saved = [line for line in saved if line.split("|", 1)[0].split(".", 1)[0] not in refreshed_ids] + fresh
            path.write_text("\n".join(saved) + ("\n" if saved else ""), encoding="utf-8")
    rows = csv.DictReader(io.StringIO("\n".join(saved)), ACCOUNT_FIELDS, delimiter="|")
    by_job = {}
    for row in rows:
        job_id = row["JobIDRaw"].split(".", 1)[0]
        if job_id in ids:
            by_job.setdefault(job_id, []).append(row)
    return by_job


def memory_mib(value):
    match = re.fullmatch(r"([0-9.]+)([KMGTP]?)", value or "")
    if not match:
        return None
    return float(match[1]) * 1024 ** ({"": -2, "K": -1, "M": 0, "G": 1, "T": 2, "P": 3}[match[2]])


def charge_rate(cpus, memory_gib, gpus):
    # CARC Discovery's published per-minute rates for CPUs, RAM, and A100s.
    return cpus + memory_gib / 4 + 8 * gpus


def slurm_seconds(value):
    day, separator, remainder = value.partition("-")
    fields = (remainder if separator else value).split(":")
    if len(fields) > 3 or not all(field.isdigit() for field in fields) or (separator and not day.isdigit()):
        return None
    numbers = list(map(int, fields))
    if separator:
        return int(day) * 86400 + sum(number * unit for number, unit in zip(numbers, (3600, 60, 1)))
    if len(numbers) == 1:
        return numbers[0] * 60
    return sum(number * unit for number, unit in zip(reversed(numbers), (1, 60, 3600)))


def resources(job, records):
    allocation = next((row for row in reversed(records) if row["JobIDRaw"] == job.get("slurm_id")), {})
    tres = dict(item.split("=", 1) for item in allocation.get("AllocTRES", "").split(",") if "=" in item)
    elapsed = allocation.get("ElapsedRaw", "")
    cpus = allocation.get("AllocCPUS", "")
    total_memory_mib = memory_mib(tres.get("mem"))
    rss = [value for row in records if (value := memory_mib(row.get("MaxRSS"))) is not None]
    info = dict(zip(RESOURCE_FIELDS[:8], (allocation.get(key, "") for key in
                ("State", "ExitCode", "ElapsedRaw", "AllocCPUS", "NNodes", "NTasks", "AllocTRES", "TotalCPU"))))
    info.update(max_task_rss_mib=max(rss, default=""), slurm_nodelist=allocation.get("NodeList", ""))
    if elapsed.isdigit() and cpus.isdigit() and int(cpus) > 0:
        gpus = int(tres.get("gres/gpu", job["gpus"]))
        duration = int(elapsed)
        info["cpu_core_hours"] = int(cpus) * duration / 3600
        info["gpu_hours"] = gpus * duration / 3600
        if "billing" in tres:
            info["billing_tres_hours"] = float(tres["billing"]) * duration / 3600
        if total_memory_mib is not None:
            info["estimated_service_units"] = charge_rate(int(cpus), total_memory_mib / 1024, gpus) * duration / 60
    return info


def attempts(directory, job):
    if not job.get("job_dir"):
        return None, {}
    candidates = list((directory / job["job_dir"]).glob("attempt-*"))
    if not candidates:
        return None, {}
    # A requeued job can have several attempts. Never combine their repetitions.
    latest = max(candidates, key=lambda path: (path.stat().st_ctime_ns, path.name))
    hardware = latest / "hardware.txt"
    hardware_text = hardware.read_text(encoding="utf-8", errors="replace") if hardware.exists() else ""
    cpus = re.findall(r"^\s*(?:\d+:\s*)?Model name:[ \t]*(.+)$", hardware_text, re.MULTILINE)
    gpus = re.findall(r"GPU \d+:[ \t]*(.+?)[ \t]*\(UUID:", hardware_text)
    return latest, {"attempt": str(latest.relative_to(directory)),
                    "hardware_log": str(hardware.relative_to(directory)) if hardware.exists() else "",
                    "cpu_models": " / ".join(sorted({model.strip() for model in cpus})),
                    "gpu_models": " / ".join(sorted(set(gpus)))}


def read_measurement(path, job):
    with path.open(newline="", encoding="utf-8") as file:
        rows = list(csv.DictReader(file))
    if len(rows) != 1:
        raise ValueError("Expected exactly one simulator CSV row")
    row = rows[0]
    if (row["simulation"] != job["case"] or row["backend"] != job["backend"] or
            int(row["steps"]) != job["steps"] or float(row["dt"]) != float(job["dt"]) or
            int(row["mpi_processes"]) != (job["ranks"] if job["backend"] in ("mpi", "hybrid") else 1) or
            int(row["trajectory_enabled"]) != (job["output"] != "none") or
            (job["output"] != "none" and row["output_format"] != job["output"])):
        raise ValueError("Simulator CSV does not match the planned workload or layout")
    generated = job["generated_particles"]
    if generated is not None and int(row["initial_particles"]) != generated + job["manual_particles"]:
        raise ValueError("Unexpected initial particle count")
    values = {name: float(row[name]) for name in TIMINGS}
    if any(not math.isfinite(time) or time < 0 for time in values.values()):
        raise ValueError("Invalid timing value")
    values.update({name: int(row[name]) for name in COUNTERS if row.get(name)})
    if job["output"] == "none":
        values["trajectory_bytes"] = 0
    else:
        filename = "trajectory.csv" if job["output"] == "csv" else "trajectory.bin"
        values["trajectory_bytes"] = (path.parent / "output" / job["case"] / filename).stat().st_size
    return values


def repetition(directory, job, attempt, number, state):
    rep = attempt / f"rep-{number:04d}" if attempt else None
    data = {"repetition": number, "status": job["submit_status"], "reason": job.get("reason", "")}
    if job["submit_status"] != "submitted":
        return data
    if rep and rep.exists():
        data["repetition_dir"] = str(rep.relative_to(directory))
        exit_file = rep / "exit-status.txt"
        code = exit_file.read_text(encoding="utf-8").strip() if exit_file.exists() else ""
        if code:
            data["exit_status"] = code
            if code != "0":
                data.update(status="timed_out" if state == "TIMEOUT" else "failed",
                            reason="nonzero simulator or Slurm step exit")
            else:
                try:
                    actual = hashlib.sha256((attempt / "effective.ini").read_bytes()).hexdigest()
                    if actual != job["workload"]:
                        raise ValueError("Effective simulator configuration differs from the plan")
                    data.update(read_measurement(rep / "benchmark.csv", job))
                except (OSError, ValueError, TypeError, KeyError) as error:
                    data.update(status="invalid_result", reason=str(error))
                else:
                    data.update(status="completed", reason="")
            return data
    if state == "TIMEOUT":
        data.update(status="timed_out" if rep and rep.exists() else "not_run", reason="Slurm TIMEOUT")
    elif state in ("PENDING", "RUNNING", "CONFIGURING", "COMPLETING", "REQUEUED", "SUSPENDED"):
        data.update(status=state.lower(), reason="Slurm " + state)
    elif state:
        data.update(status="missing_result" if state == "COMPLETED" else "failed",
                    reason="Slurm " + state + " without a completed repetition")
    else:
        data.update(status="accounting_unavailable", reason="No final Slurm record or repetition exit status")
    return data


def consolidate(directory, jobs, accounting):
    measurements, summary = [], []
    for job in jobs:
        allocation = resources(job, accounting.get(job.get("slurm_id"), []))
        state = allocation["slurm_state"].split()[0].rstrip("+") if allocation["slurm_state"] else ""
        attempt, hardware = attempts(directory, job)
        common = dict(job, **hardware, experiments="|".join(job["experiments"]))
        reps = [repetition(directory, job, attempt, number, state) for number in range(1, REPETITIONS + 1)]
        measurements.extend(dict(common, **rep) for rep in reps)
        completed = [rep for rep in reps if rep["status"] == "completed"]
        row = dict(common, **allocation, completed_repetitions=len(completed))
        if (len(completed) == REPETITIONS and (not state or state == "COMPLETED") and
                allocation["slurm_exit_code"] in ("", "0:0")):
            row["status"] = "completed"
            for field in TIMINGS + COUNTERS:
                if all(field in rep for rep in completed):
                    row[f"median_{field}"] = median(rep[field] for rep in completed)
        else:
            statuses = {rep["status"] for rep in reps if rep["status"] != "completed"}
            row["status"] = "timed_out" if state == "TIMEOUT" else "|".join(sorted(statuses)) or "failed"
            row["reason"] = "; ".join(sorted({rep["reason"] for rep in reps if rep["reason"]}))
        summary.append(row)
    compare(summary)
    return measurements, summary


def compare(rows):
    completed = [row for row in rows if row["status"] == "completed"]
    serial = {row["workload"]: row for row in completed if row["backend"] == "serial"}

    def weak_key(row):
        return (row["case"], row["backend"], row["ranks_per_node"], row["threads"], row.get("cpu_models", ""))

    weak_base = {weak_key(row): row for row in completed if "weak" in row["experiments"] and row["nodes"] == 1}
    for row in completed:
        elapsed = row["median_execution_s"]
        baseline = serial.get(row["workload"])
        if baseline and elapsed > 0:
            row["serial_cpu_models"] = baseline.get("cpu_models", "")
            if row["backend"] == "cuda":
                row["cuda_speedup"] = baseline["median_execution_s"] / elapsed
            elif row is baseline or (row.get("cpu_models") and row["cpu_models"] == baseline.get("cpu_models")):
                row["serial_speedup"] = baseline["median_execution_s"] / elapsed
                row["cpu_efficiency"] = row["serial_speedup"] / row["cores"]
        if "weak" in row["experiments"]:
            row["weak_pairs_per_core"] = row["median_pair_evaluations"] / row["cores"]
            reference = weak_base.get(weak_key(row))
            if reference and (row is reference or row.get("cpu_models")) and elapsed > 0:
                ref_pairs = reference["median_pair_evaluations"] / reference["cores"]
                if ref_pairs > 0:
                    row["weak_efficiency"] = (reference["median_execution_s"] / elapsed *
                                              row["weak_pairs_per_core"] / ref_pairs)
        if row["phase"] == "test":
            writing = row["median_file_writing_s"]
            initialization = min(row["median_initialization_s"], max(0, elapsed - writing))
            projection = initialization + max(0, elapsed - writing - initialization) * row["full_steps"] / row["steps"]
            if row["frames"]:
                projection += writing * row["full_frames"] / row["frames"]
            row["projected_full_execution_s"] = projection
            slurm_elapsed = row.get("slurm_elapsed_s", "")
            overhead = max(0, int(slurm_elapsed) - REPETITIONS * elapsed) if slurm_elapsed.isdigit() else 0
            row["projected_full_job_s"] = REPETITIONS * projection + overhead
            limit = slurm_seconds(row["time_limit"])
            if limit is not None:
                row["projected_over_time_limit"] = int(row["projected_full_job_s"] > limit)
            cpus = row.get("alloc_cpus", "")
            cpu_count = int(cpus) if cpus.isdigit() and int(cpus) else row["cores"]
            rate = charge_rate(cpu_count, row["nodes"] * row["memory_gib_per_node"], row["gpus"])
            row["projected_full_service_units"] = row["projected_full_job_s"] * rate / 60


def report(directory, offline):
    jobs = load_manifest(directory)["jobs"]
    measurements, summary = consolidate(directory, jobs, collect_accounting(directory, jobs, offline))
    write_csv(directory / "measurements.csv",
              JOB_FIELDS + HARDWARE_FIELDS + ("repetition", "status", "reason", "exit_status", "repetition_dir")
              + TIMINGS + COUNTERS, measurements)
    write_csv(directory / "summary.csv", JOB_FIELDS + HARDWARE_FIELDS + RESOURCE_FIELDS
              + ("status", "reason", "completed_repetitions")
              + tuple("median_" + field for field in TIMINGS + COUNTERS) + COMPARISON_FIELDS, summary)
    print(f"{directory / 'summary.csv'} ({sum(row['status'] == 'completed' for row in summary)}/{len(summary)} jobs complete)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--offline", action="store_true", help="reuse saved accounting and local logs")
    args = parser.parse_args()
    report(args.directory.resolve(), args.offline)
