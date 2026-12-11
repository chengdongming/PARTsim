import json
import os
from fractions import Fraction
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory
import unittest

from experiments.pipeline.simulation_engine import materialize_simulation_inputs
from experiments.pipeline.task_identity import runtime_task_name_for_source_id


ROOT = Path(__file__).resolve().parents[1]


class OverheadTraceTests(unittest.TestCase):
    def run_trace(self, policy, jobs, supply):
        binary = Path(os.getenv("PARTSIM_TEST_BINARY", ROOT / "build/rtsim/rtsim")).resolve()
        if not binary.is_file():
            self.skipTest("rebuild PARTsim or set PARTSIM_TEST_BINARY")

        payload = tuple(
            dict(task_id=name, priority_rank=rank, C=cost, D=period, T=period,
                 P=str(Fraction(93 * factor, 2_000_000)), workload="control",
                 arrival_offset=release)
            for rank, (name, period, cost, release, factor) in enumerate(jobs)
        )
        with TemporaryDirectory() as temporary:
            directory = Path(temporary)
            system, taskset = materialize_simulation_inputs(
                ROOT / "configs/templates/system_config_unified_template.yml",
                directory, payload, processors=2, initial_battery=Fraction(0),
                battery_capacity=Fraction(1, 100), scheduler_id=f"gpfp_asap_{policy}",
                service_curve=dict(solar_scale="1", use_real_solar_data=False),
                release_horizon=2,
                task_energy_factors={
                    name: str(factor) for name, _, _, _, factor in jobs
                },
            )
            legacy_fields = ("day_of_year|time_of_day_ms|base_harvesting_rate|"
                             "harvesting_scale|use_real_solar_data|solar_data_file|"
                             "pv_efficiency|pv_area_m2")
            config = re.sub(rf"(?m)^  (?:{legacy_fields}):.*\n", "",
                            system.read_text(encoding="utf-8"))
            config += ("\n\nharvesting:\n  source: scaled_piecewise\n"
                       "  scaled_piecewise:\n    scale_w: 0.05\n    segments:\n")
            for tick, multiplier in enumerate(supply):
                config += (f"      - start_ms: {tick}\n        end_ms: {tick + 1}\n"
                           f"        multiplier: {multiplier}\n")
            system.write_text(config, encoding="utf-8")
            trace_file = directory / "trace.json"
            run = subprocess.run(
                [str(binary), str(system), str(taskset), str(len(supply)),
                 "-t", str(trace_file), "--energy-timing", "same-slot",
                 "--semantic-traces", "--taskset-semantic-hash", "a" * 64,
                 "--run-id", f"overhead-trace-{policy}"],
                cwd=directory, capture_output=True, text=True, timeout=30,
            )
            self.assertEqual(run.returncode, 0, run.stderr[-3000:])
            trace = json.loads(trace_file.read_text(encoding="utf-8"))
            self.assertTrue(trace["simulation_completed"])
            return trace["events"]

    def test_priority_preemption_and_cross_core_resume(self):
        # H displaces L in slot 1. M finishes while H is still running, so L
        # resumes on M's core at 2. The core assigned to M may vary by run.
        jobs = (("H", 10, 2, 1, 1), ("M", 20, 2, 0, 1), ("L", 30, 4, 0, 1))
        for policy in ("block", "nonblock"):
            with self.subTest(policy=policy):
                events = self.run_trace(policy, jobs, [2] * 6)
                transitions = [
                    event for event in events
                    if event["event_type"] in ("scheduled", "descheduled")
                    and event["task_name"] == runtime_task_name_for_source_id("L")
                ]
                self.assertEqual(
                    [(event["event_type"], int(event["time"]), int(event["arrival_time"]))
                     for event in transitions],
                    [("scheduled", 0, 0), ("descheduled", 1, 0), ("scheduled", 2, 0)],
                )
                start, stop, resume = transitions
                self.assertEqual({start["cpu_id"], resume["cpu_id"]}, {0, 1})
                self.assertEqual(stop["cpu_id"], start["cpu_id"])
                self.assertEqual(stop["reason"], "preemption")
                self.assertEqual(stop["preempted_by"], "higher_priority_task")
                decision = next(event for event in events
                                if event["event_type"] == "scheduler_decision"
                                and int(event["time"]) == 1)
                self.assertEqual(len(decision["ready_jobs"]), 3)
                self.assertEqual(decision["energy_comparison_count"], 2)

    def test_energy_rejection_while_another_job_continues(self):
        # After H's debit in slot 1, the residual budget can run K, but
        # cannot cover L. AN tries K, while AB stops at L.
        jobs = (("H", 10, 3, 0, 1), ("L", 20, 3, 0, 3), ("K", 30, 1, 1, 1))
        for policy, selected, comparisons in (
            ("block", ["H"], 2),
            ("nonblock", ["H", "K"], 3),
        ):
            with self.subTest(policy=policy):
                events = self.run_trace(policy, jobs, [4, 2, 4, 4, 4, 4])
                decision = next(event for event in events
                                if event["event_type"] == "scheduler_decision"
                                and int(event["time"]) == 1)
                self.assertEqual(
                    [job["task_name"] for job in decision["selected_jobs"]],
                    [runtime_task_name_for_source_id(name) for name in selected],
                )
                self.assertEqual(decision["energy_comparison_count"], comparisons)
                stops = [event for event in events if event["event_type"] == "descheduled"]
                self.assertEqual(len(stops), 1)
                stop = stops[0]
                self.assertEqual(int(stop["time"]), 1)
                self.assertEqual(stop["task_name"], runtime_task_name_for_source_id("L"))
                self.assertEqual(stop["reason"], "insufficient_energy")
                self.assertEqual(stop["preempted_by"], "energy_insufficient")
