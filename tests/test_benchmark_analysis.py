import math
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts" / "discovery"))
import benchmark_analysis as analysis


def row(backend, elapsed=1, **changes):
    return dict({
        "phase": "full", "case": "cloud", "mode": "random", "generated_particles": "37",
        "manual_particles": "2", "steps": "100", "dt": "0.001", "collisions_enabled": "False",
        "median_initial_particles": "39", "output": "none", "frames": "0", "workload": "fixture",
        "experiments": "backends", "backend": backend, "median_execution_s": str(elapsed),
        "nodes": "1", "ranks_per_node": "1", "threads": "1", "cpu_models": "fixture CPU", "gpu_models": "",
    }, **changes)


class BenchmarkAnalysisTests(unittest.TestCase):
    def test_speedup_requires_matching_workload_and_cpu(self):
        serial = row("serial", 8)
        self.assertEqual(analysis.speedup(row("mpi", 2), serial), 4)
        for changes in ({"steps": "200"}, {"median_initial_particles": "37"},
                        {"collisions_enabled": "True"}, {"cpu_models": "different CPU"}, {"output": "csv"}):
            self.assertIsNone(analysis.speedup(row("mpi", 2, **changes), serial))
        self.assertEqual(analysis.speedup(row("cuda", 2, cpu_models="GPU node CPU"), serial), 4)

    def test_matched_sets_exclude_scaling_duplicates_and_keep_hardware_distinct(self):
        primary = [row(backend) for backend in analysis.BACKENDS]
        scaled = row("mpi", experiments="strong", nodes="2")
        second = [row(backend, cpu_models="other CPU", workload="other case") for backend in analysis.BACKENDS]
        groups = analysis.baseline_groups([*primary, scaled, *second])
        self.assertEqual(sorted(map(len, analysis.matched_cohorts(groups).values())), [1, 1])
        groups = analysis.baseline_groups([*primary, row("mpi", nodes="2")])
        self.assertFalse(analysis.matched_cohorts(groups))
        self.assertAlmostEqual(analysis.geometric_mean([.5, 8]), 2)

    def test_timing_residual_excludes_overlapping_mpi_timers(self):
        measurement = dict(execution_s="10", gravity_s="4", collision_processing_s="2", integration_s="1",
                           initialization_s="1", file_writing_s="0", mpi_communication_s="5")
        parts = analysis.timing_parts(measurement)
        self.assertTrue(math.isclose(sum(parts), 1))
        self.assertAlmostEqual(parts[-1], .2)
        self.assertIsNone(analysis.timing_parts(dict(measurement, gravity_s="12")))
        self.assertIsNone(analysis.timing_parts(dict(measurement, gravity_s="")))

    def test_gravity_speedup_uses_its_own_timing(self):
        serial = row("serial", 10, median_gravity_s="9")
        cuda = row("cuda", 5, median_gravity_s="1.5")
        self.assertEqual(analysis.speedup(cuda, serial), 2)
        self.assertEqual(analysis.speedup(cuda, serial, "median_gravity_s"), 6)
        self.assertIsNone(analysis.speedup(dict(cuda, median_gravity_s="0"), serial, "median_gravity_s"))

    def test_balanced_heatmap_pages_and_partial_accounting(self):
        rows = list(range(50))
        pages = list(analysis.balanced_pages(rows, 24))
        self.assertEqual([len(page) for page in pages], [16, 17, 17])
        self.assertEqual([row for page in pages for row in page], rows)
        self.assertEqual(analysis.measured_total([{"su": ""}, {"su": "2.5"}, {"su": "0"}], "su"), (2.5, 2))
        self.assertEqual(analysis.measured_total([{"su": ""}], "su"), (None, 0))
