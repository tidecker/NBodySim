"""Local benchmark workflow tests with temporary inputs and fake Slurm records."""

import argparse
import csv
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts" / "discovery"))
import benchmark_report as report
import benchmark_suite as suite
from benchmark_plots import default_size


SOURCE = """# Source fixture
[simulation]
name = bang_medium
mode = random
particles = 14
dt = 0.02
duration = 0.14
seed = 124
collisions = false
output-interval = 1

[visualization]
trails = true

[simulation]
name = mixed
mode = random
dt = 0.01
steps = 305
collisions = true
[particle]
name = fixed
mass = 102
radius = 0.25
position = 0,0,0
velocity = 0,0,0
color = 1,2,3
fixed = true

[simulation]
name = custom
mode = custom
dt = 0.04
duration = 1
[particle]
name = anchor
mass = 8
radius = 0.1
position = 2,0,0
velocity = 0,0,0
color = 4,5,6
fixed = true
"""


class BenchmarkSuiteTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name)
        self.source = self.directory / "simulations.txt"
        self.source.write_bytes(SOURCE.encode("utf-8"))
        self.preamble, self.cases = suite.read_cases(self.source)
        (self.directory / "cases").mkdir()
        self.args = argparse.Namespace(phase="full", case=None, sizes=suite.DEFAULT_SIZES,
                                       scaling_case="bang_medium", scaling_size=1000,
                                       mpi_ranks_per_node=4, hybrid_ranks_per_node=2, hybrid_threads=2,
                                       max_nodes=None, max_cores_per_node=16, exclude=[],
                                       cpu_partition="main", gpu_partition="gpu", mem_gib=4,
                                       cpu_time="01:00:00", gpu_time="00:15:00", io_max_frames=3)

    def job(self, jobs, backend, name="bang_medium", generated=1000, nodes=1, output="none"):
        return next(job for job in jobs if (job["case"], job["backend"], job["generated_particles"],
                                            job["nodes"], job["output"]) ==
                    (name, backend, generated, nodes, output))

    def test_generation_preserves_physics_and_custom_blocks(self):
        suite.generate_configs(self.directory, self.preamble, self.cases, suite.DEFAULT_SIZES)
        self.assertEqual(self.source.read_bytes(), SOURCE.encode())
        self.assertEqual({path.name for path in self.directory.glob("benchmark_*.txt")},
                         {"benchmark_100.txt", "benchmark_500.txt", "benchmark_1000.txt"})
        for size in suite.DEFAULT_SIZES:
            _, generated = suite.read_cases(self.directory / f"benchmark_{size}.txt")
            self.assertEqual([case.name for case in generated], [case.name for case in self.cases])
            for original, resized in zip(self.cases, generated):
                if original.mode == "custom":
                    self.assertEqual(original.lines, resized.lines)
                    continue
                expected = dict(original.settings, particles=str(size))
                self.assertEqual(resized.settings, expected)
                if original.manual:
                    self.assertEqual("".join(resized.lines).split("[particle]")[1].strip(),
                                     "".join(original.lines).split("[particle]")[1].strip())

    def test_custom_count_cli_and_single_particle_scaling(self):
        directory = self.directory / "custom-campaign"
        command = [sys.executable, suite.__file__, "plan", "--phase", "full", "--source", str(self.source),
                   "--directory", str(directory), "--case", "bang_medium"]
        subprocess.run([*command, "--sizes", "701", "37", "701", "--scaling-size", "1"],
                       check=True, capture_output=True)
        jobs = suite.load_manifest(directory)["jobs"]
        self.assertEqual({job["generated_particles"] for job in jobs}, {1, 37, 701})
        self.assertTrue(any(job["generated_particles"] == 1 and "strong" in job["experiments"] for job in jobs))
        self.assertFalse(any("weak" in job["experiments"] for job in jobs))
        self.assertEqual({path.name for path in directory.glob("benchmark_*.txt")},
                         {"benchmark_1.txt", "benchmark_37.txt", "benchmark_701.txt"})
        for flag, value in (("--sizes", "0"), ("--scaling-size", "-1")):
            result = subprocess.run([*command, flag, value], capture_output=True, text=True)
            self.assertEqual(result.returncode, 2)
            self.assertIn("must be positive", result.stderr)

    def test_plot_default_uses_completed_experiments(self):
        rows = [{"generated_particles": "701", "experiments": "backends"},
                {"generated_particles": "37", "experiments": "backends|strong|io"},
                {"generated_particles": "901", "experiments": "weak"}]
        self.assertEqual(default_size(rows), "37")
        self.assertEqual(default_size(rows[:1]), "701")
        self.assertEqual(default_size([{"generated_particles": "", "experiments": "backends"}]), "")

    def test_omitted_scaling_size_uses_largest_requested_count(self):
        directory = self.directory / "implicit-scaling"
        subprocess.run([sys.executable, suite.__file__, "plan", "--phase", "full",
                        "--source", str(self.source), "--directory", str(directory),
                        "--case", "bang_medium", "--sizes", "73", "37"], check=True, capture_output=True)
        jobs = suite.load_manifest(directory)["jobs"]
        self.assertEqual({job["generated_particles"] for job in jobs if "strong" in job["experiments"]}, {73})
        self.assertEqual({path.name for path in directory.glob("benchmark_*.txt")},
                         {"benchmark_37.txt", "benchmark_73.txt"})

    def test_weak_scaling_preserves_exact_large_counts(self):
        base = 2**63 + 123
        self.assertEqual(suite.weak_particles(base, 4, 4), base)
        self.assertEqual(suite.weak_particles(3, 3, 2), 3)  # Equidistant pair counts choose the smaller size.

    def test_targeted_layouts_weak_work_and_bounded_io(self):
        jobs = suite.make_plan(self.args, self.cases, self.directory)
        custom = [job for job in jobs if job["case"] == "custom"]
        self.assertEqual(len(custom), 5)
        strong = [job for job in jobs if "strong" in job["experiments"]]
        for backend in ("mpi", "hybrid"):
            self.assertEqual({job["nodes"] for job in strong if job["backend"] == backend}, set(suite.SCALE))
        self.assertEqual({job["threads"] for job in strong if job["backend"] == "openmp"}, set(suite.SCALE))
        self.assertTrue(all(job["cores"] == 16 for job in jobs if "placement" in job["experiments"]))
        self.assertTrue(all(job["ranks"] * job["threads"] == job["cores"] for job in jobs))
        weak = next(job for job in jobs if "weak" in job["experiments"] and job["backend"] == "mpi"
                    and job["nodes"] == 16)
        particles = weak["generated_particles"]
        self.assertLess(abs(particles * (particles - 1) / (1000 * 999 * 16) - 1), 0.001)
        for fmt in ("csv", "binary"):
            output = self.job(jobs, "serial", output=fmt)
            self.assertEqual(output["frames"], self.args.io_max_frames)
            self.assertEqual(output["steps"], 7)
            self.assertEqual(output["dt"], "0.02")
            _, cases = suite.read_cases(self.directory / output["config"])
            self.assertEqual(cases[0].settings["output_format"], fmt)
            self.assertEqual(cases[0].settings["duration"], "0.14")

    def test_preliminary_steps_and_exclusions(self):
        self.args.phase = "test"
        self.args.exclude = ["*.cuda.*"]
        jobs = suite.make_plan(self.args, self.cases, self.directory)
        self.assertTrue(all(job["steps"] == 100 for job in jobs))
        self.assertTrue(all(job["submit_status"] == "skipped" for job in jobs
                            if job["nodes"] > 2 or job["backend"] == "cuda"))
        serial = self.job(jobs, "serial")
        _, cases = suite.read_cases(self.directory / serial["config"])
        self.assertEqual(cases[0].settings["steps"], "100")
        self.assertEqual(cases[0].settings["dt"], "0.02")
        self.assertNotIn("duration", cases[0].settings)

    def test_failed_submission_stays_failed_in_report(self):
        job = self.job(suite.make_plan(self.args, self.cases, self.directory), "serial")
        source = self.directory / "stage"
        source.mkdir()
        (source / "nbody_sim").write_bytes(b"executable fixture")
        suite.write_manifest(self.directory, {"jobs": [job], "build_dir": str(source),
                                              "mpi_plugin": "pmix_v5", "account": "test", "cpu_constraint": None})
        refused = subprocess.CompletedProcess(args=[], returncode=1, stdout="", stderr="mock queue limit")
        with patch.object(suite.shutil, "which", return_value="mock-sbatch"), \
                patch.object(suite.subprocess, "run", return_value=refused):
            with self.assertRaisesRegex(ValueError, "submissions need review"):
                suite.submit(self.directory, None)
        measurements, summary = report.consolidate(self.directory, suite.load_manifest(self.directory)["jobs"], {})
        self.assertTrue(all(row["status"] == "submit_failed" for row in measurements))
        self.assertEqual(summary[0]["reason"], "mock queue limit")
        self.assertNotIn("median_execution_s", summary[0])

    def test_submission_flags_limit_and_disjoint_snapshot(self):
        jobs = suite.make_plan(self.args, self.cases, self.directory)
        cuda = self.job(jobs, "cuda", output="binary")
        cpu = self.job(jobs, "mpi", nodes=2)
        source = self.directory / "source-bin"
        source.mkdir()
        (source / "nbody_sim").write_bytes(b"executable fixture")
        suite.write_manifest(self.directory, {"jobs": [cuda, cpu], "build_dir": str(source),
                                              "mpi_plugin": "pmix_v5", "account": "test", "cpu_constraint": "node"})
        first = self.directory / "jobs" / "cuda.fixture"
        second = self.directory / "jobs" / "mpi.fixture"
        stdout = [f"Job 313;discovery\nResults {first}\n", f"Job 314\nResults {second}\n"]
        results = [subprocess.CompletedProcess(args=[], returncode=0, stdout=out, stderr="") for out in stdout]
        with patch.object(suite.shutil, "which", return_value="mock-sbatch"), \
                patch.object(suite.subprocess, "run", side_effect=results) as run:
            suite.submit(self.directory, 1)
            self.assertEqual(suite.load_manifest(self.directory)["jobs"][1]["submit_status"], "planned")
            suite.submit(self.directory, None)
        manifest = suite.load_manifest(self.directory)
        self.assertEqual([job["slurm_id"] for job in manifest["jobs"]], ["313", "314"])
        self.assertEqual((self.directory / "bin" / "nbody_sim").read_bytes(), b"executable fixture")
        cuda_call, cpu_call = run.call_args_list
        self.assertEqual(cuda_call.args[0][2:6], ["cuda", "1", "1", "1"])
        self.assertIn("--partition=gpu", cuda_call.args[0])
        self.assertEqual(cuda_call.kwargs["env"]["NBODY_BENCHMARK_TRAJECTORY"], "1")
        self.assertEqual(cuda_call.kwargs["env"]["NBODY_GPU_TYPE"], "a100")
        self.assertEqual(cpu_call.args[0][2:6], ["mpi", "2", "8", "1"])
        self.assertIn("--partition=main", cpu_call.args[0])
        self.assertIn("--constraint=node", cpu_call.args[0])
        self.assertEqual(cpu_call.kwargs["env"]["NBODY_TRAJECTORY"], "0")
        self.assertEqual(cpu_call.kwargs["env"]["NBODY_REPETITIONS"], "5")

    def fixture(self, job, samples, model):
        job.update(submit_status="submitted", slurm_id=str(100 + len(list(self.directory.glob("job-*")))),
                   job_dir=f"job-{job['id']}")
        attempt = self.directory / job["job_dir"] / "attempt-fixture"
        attempt.mkdir(parents=True)
        (attempt / "effective.ini").write_bytes((self.directory / job["config"]).read_bytes())
        (attempt / "hardware.txt").write_text(f"0: Model name: {model}\n", encoding="utf-8")
        for number in range(1, samples + 1):
            rep = attempt / f"rep-{number:04d}"
            rep.mkdir()
            (rep / "exit-status.txt").write_text("0\n")
            row = dict.fromkeys(report.TIMINGS, 0.1)
            row.update(
                simulation=job["case"], backend=job["backend"], steps=job["steps"], dt=job["dt"],
                mpi_processes=job["ranks"], initial_particles=job["generated_particles"],
                trajectory_enabled=int(job["output"] != "none"), output_format=job["output"],
                final_particles=job["generated_particles"], pair_evaluations=100,
                execution_s=number + (2 if job["backend"] == "serial" else 0),
            )
            if job["output"] != "none":
                output = rep / "output" / job["case"]
                output.mkdir(parents=True)
                (output / "trajectory.bin").write_bytes(b"trajectory fixture")
            with (rep / "benchmark.csv").open("w", newline="", encoding="utf-8") as file:
                writer = csv.DictWriter(file, fieldnames=list(row))
                writer.writeheader()
                writer.writerow(row)
        return attempt

    def test_reporting_medians_statuses_resources_and_baselines(self):
        self.args.phase = "test"
        jobs = suite.make_plan(self.args, self.cases, self.directory)
        serial, openmp, cuda = [self.job(jobs, backend) for backend in ("serial", "openmp", "cuda")]
        binary = self.job(jobs, "serial", output="binary")
        timeout = self.job(jobs, "mpi", nodes=2)
        other_hardware = self.job(jobs, "hybrid")
        skipped = self.job(jobs, "mpi", nodes=16)
        completed = [serial, openmp, cuda, binary, other_hardware]
        for index, job in enumerate(completed):
            self.fixture(job, 5, "CPU A" if index < 4 else "CPU B")
        attempt = self.fixture(timeout, 2, "CPU A")
        (attempt / "rep-0003").mkdir()
        allocation = dict(zip(report.ACCOUNT_FIELDS, [timeout["slurm_id"], "TIMEOUT", "0:0",
                          "120", "8", "2", "8", "billing=10,cpu=8,mem=8G", "00:02:00", "", "host[1-2]"]))
        step = dict(allocation, JobIDRaw=timeout["slurm_id"] + ".0", MaxRSS="256M")
        individual, summary = report.consolidate(self.directory, [*completed, timeout, skipped],
                                                 {timeout["slurm_id"]: [allocation, step]})
        s, o, c, b, other, t, skip = summary
        self.assertEqual(len(individual), 35)
        self.assertEqual(s["median_execution_s"], 5)
        self.assertAlmostEqual(o["serial_speedup"], 5 / 3)
        self.assertAlmostEqual(o["cpu_efficiency"], 5 / 12)
        self.assertAlmostEqual(c["cuda_speedup"], 5 / 3)
        self.assertNotIn("cpu_efficiency", c)
        self.assertNotIn("serial_speedup", other)
        self.assertEqual(b["median_trajectory_bytes"], len(b"trajectory fixture"))
        self.assertEqual(t["status"], "timed_out")
        self.assertEqual(t["completed_repetitions"], 2)
        self.assertNotIn("median_execution_s", t)
        self.assertEqual(t["estimated_service_units"], 20)
        self.assertEqual(t["max_task_rss_mib"], 256)
        self.assertEqual([r["status"] for r in individual if r["id"] == timeout["id"]],
                         ["completed", "completed", "timed_out", "not_run", "not_run"])
        self.assertEqual(skip["status"], "skipped")
        self.assertGreater(s["projected_full_execution_s"], 0)
        self.assertEqual(s["projected_over_time_limit"], 0)
        self.assertEqual(report.slurm_seconds("1-00:30:00"), 88200)


if __name__ == "__main__":
    unittest.main()
