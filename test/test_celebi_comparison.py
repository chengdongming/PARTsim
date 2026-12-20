from fractions import Fraction
import itertools
import json
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import unittest

from experiments.celebi.replay import (
    Job, Task, _OfflineLedger, _ThresholdPeriod, compare, partition_tasks, run_core,
)

FIGURE_HARVEST = [1, 0, 1, 0, 2, 2, 1, 0, 2, 2, 2, 0, 0, 1, 2, 1, 2, 2, 2, 0]


class CelebiPaperExamples(unittest.TestCase):
    def test_figure_2_harvest_nop_and_compute_are_distinct(self):
        result = compare([Task("t1", 1, 5, 3)], 1, [1, 0, 1, 1, 2], trace=True)
        for method in result["methods"].values():
            slots = method["cores"][0]["slots"]
            self.assertEqual([s["action"] for s in slots], ["HARVEST", "NOP", "HARVEST", "HARVEST", "COMPUTE"])
            self.assertEqual([s["after"] for s in slots], [1, 1, 2, 3, 0])

    def test_figures_4_and_5_full_traces(self):
        result = compare([Task("t1", 1, 10, 6), Task("t2", 3, 20, 3)],
                         1, FIGURE_HARVEST, trace=True)
        examples = {
            "CELEBI-OFFLINE": (
                [(7, 0), (11, 1), (12, 1), (18, 0), (19, 1)],
                [1, 1, 2, 2, 4, 6, 7, 1, 3, 5, 7, 4, 1, 2, 4, 5, 7, 9, 3, 0],
            ),
            "CELEBI-ONLINE": (
                [(6, 0), (11, 1), (12, 1), (15, 1), (19, 0)],
                [1, 1, 2, 2, 4, 6, 0, 0, 2, 4, 6, 3, 0, 1, 3, 0, 2, 4, 6, 0],
            ),
        }
        for name, (execution, battery) in examples.items():
            result_method = result["methods"][name]
            core = result_method["cores"][0]
            self.assertEqual([(s["t"], core["jobs"][s["job"]]["task"])
                              for s in core["slots"] if s["job"] is not None], execution)
            self.assertEqual([s["after"] for s in core["slots"]], battery)
            self.assertTrue(result_method["wholepass"])

    def test_failed_offline_trial_does_not_strand_a_committed_job(self):
        jobs = [Job(0, 0, 4, 1, 4), Job(1, 0, 5, 1, 2)]
        replay = run_core(jobs, [2, 1, 2, 0, 0], 0, 5, online=False, threshold=1,
                          hyperperiod=20, trace=True)
        # Injecting job 1 at slot 2 can pay its debit, but would strand
        # the guaranteed job at slot 3. All failed trial placements roll back.
        self.assertEqual([s["job"] for s in replay["slots"]], [None, None, None, 0, None])
        self.assertEqual(replay["deadline_misses"], 1)
        self.assertEqual(replay["spent_energy"], 4)

    def test_offline_replacement_requires_enough_harvest_slots(self):
        result = compare([Task("a", 2, 5, 3)], 1, [2, 2, 2, 0, 1], trace=True)
        method = result["methods"]["CELEBI-OFFLINE"]
        self.assertFalse(method["wholepass"])
        core = method["cores"][0]
        self.assertEqual(core["jobs"][0]["remaining"], 2)
        self.assertEqual([s["action"] for s in core["slots"]], ["HARVEST"] * 3 + ["NOP", "HARVEST"])
        self.assertEqual([s["after"] for s in core["slots"]], [2, 4, 6, 6, 7])

    def test_online_alap_respects_short_job_windows_with_sufficient_energy(self):
        tasks = [Task("a", 1, 2, 3), Task("b", 3, 8, 3)]
        # Supply stays above the threshold, so early execution cannot mask a bad reservation.
        result = compare(tasks, 1, [2] * 8, initial=24)
        method = result["methods"]["CELEBI-ONLINE"]
        self.assertEqual(method["completed_jobs"], 5)
        short_jobs = [j for j in method["cores"][0]["jobs"] if j["task"] == 0]
        self.assertEqual([j["completion"] for j in short_jobs], [2, 4, 6, 8])

    def test_online_tries_unscheduled_jobs_when_a_reservation_cannot_pay(self):
        jobs = [Job(1, 0, 4, 4, 3), Job(0, 0, 4, 1, 1)]
        replay = run_core(jobs, [4, 4, 4, 4], 2, 6, online=True, threshold=0,
                          hyperperiod=4, trace=True)
        self.assertEqual([s["job"] for s in replay["slots"]], [1, None, None, None])
        self.assertEqual(replay["completed_jobs"], 1)
        self.assertEqual(replay["first_deadline_miss"]["task"], 1)
        self.assertEqual(replay["first_deadline_miss"]["remaining"], 4)

    def test_online_idles_without_an_early_reservation(self):
        jobs = [Job(0, 0, 5, 2, 3), Job(1, 1, 5, 1, 0)]
        replay = run_core(jobs, [4, 0, 0, 4, 0], 0, 10, online=True, threshold=0,
                          hyperperiod=5, trace=True)
        # Job 0 runs early at 1 and loses its last reservation at 3 when its
        # battery is too low. Slot 4 has enough stored energy and no reservations.
        self.assertEqual([s["job"] for s in replay["slots"]], [None, 0, 1, None, None])
        self.assertEqual(replay["slots"][-1]["action"], "NOP")
        self.assertEqual(replay["jobs"][0]["remaining"], 1)
        self.assertEqual(replay["deadline_misses"], 1)

    def test_threshold_uses_previous_period_only_and_ignores_zero_as_charger(self):
        period = _ThresholdPeriod()
        period.miss(Job(0, 0, 10, 2, 4), executed=1)
        period.observe(0, True)
        self.assertEqual(period.updated(1, 1), 1)
        self.assertEqual(period.updated(1, 5), 0)
        period.observe(4, False)
        for _ in range(4):
            period.observe(0, True)
        self.assertEqual(period.updated(3, 0), 0)

        core = run_core([Job(0, 0, 3, 1, 5), Job(0, 3, 6, 1, 5)],
                        [0, 0, 10, 0, 0, 0], 0, 20, online=True, threshold=1,
                        hyperperiod=3, trace=True)
        self.assertEqual([s["threshold"] for s in core["slots"]], [1] * 3 + [0] * 3)
        self.assertEqual(core["jobs"][1]["completion"], 4)

    def test_threshold_compares_against_energy_spent_by_partial_job(self):
        replay = run_core([Job(0, 0, 4, 3, 3)], [6, 0, 0, 8], 0, 20, online=True,
                          threshold=1, hyperperiod=4)
        self.assertEqual(replay["deadline_misses"], 1)
        self.assertEqual(replay["spent_energy"], 6)
        self.assertEqual(replay["final_energy"], 8)
        self.assertEqual(replay["final_threshold"], 0)

    def test_online_prefix_ignores_future_supply(self):
        tasks = [Task("a", 1, 3, 2), Task("b", 2, 4, 1)]
        prefix = [1, 0, 4, 1, 0, 2]
        results = [compare(tasks, 2, prefix + tail, trace=True)
                   for tail in ([0] * 6, [100] * 6)]
        core_slots = [[c["slots"][:len(prefix)] for c in r["methods"]["CELEBI-ONLINE"]["cores"]]
                      for r in results]
        self.assertEqual(*core_slots)


class PartitionedEnergyTests(unittest.TestCase):
    def test_high_supply_allows_early_execution_only_if_already_full(self):
        # The only reservation is at t=2. Both starting charges can pay for the job.
        for initial, action in [(1, "HARVEST"), (2, "COMPUTE")]:
            result = compare([Task("a", 1, 3, 1)], 1, [3, 0, 0], initial=initial,
                             capacity=2, threshold=1, trace=True)
            slots = result["methods"]["CELEBI-ONLINE"]["cores"][0]["slots"]
            self.assertEqual(slots[0]["action"], action)
            self.assertEqual(slots[0]["offered"], 3)
            self.assertEqual(slots[0]["after"], 2 if initial == 1 else 1)
            self.assertEqual(sum(slot["action"] == "COMPUTE" for slot in slots), 1)


    def test_demand_allocation_reserves_cost_and_uses_each_cores_capacity(self):
        tasks = [Task("light", 1, 2, 1), Task("heavy", 1, 2, 5)]
        result = compare(tasks, 2, [20, 0, 20, 0], initial=2, capacity=8,
                         capacity_allocation="demand", trace=True)
        scale = result["energy_scale"]
        self.assertEqual(result["task_to_core"], (0, 1))
        self.assertEqual(result["capacity_allocation"], "demand")
        self.assertIsNone(result["core_capacity"])
        self.assertEqual(tuple(Fraction(cap, scale) for cap in result["core_capacities"]),
                         (Fraction(4, 3), Fraction(20, 3)))
        for method in result["methods"].values():
            self.assertTrue(method["wholepass"])
            for core, cap, weight in zip(method["cores"], result["core_capacities"], (1, 5), strict=True):
                self.assertEqual(core["initial_energy"], scale)
                expected = Fraction(20 * weight, 6)
                self.assertEqual([Fraction(slot["offered"], scale) for slot in core["slots"]],
                                 [expected, 0, expected, 0])
                self.assertTrue(all(0 <= slot["after"] <= cap for slot in core["slots"]))

    def test_supply_weights_include_utilization_and_preserve_each_slot(self):
        tasks = [Task("a", 1, 2, 1), Task("b", 1, 4, 1)]
        offered = [Fraction(1, 3), 0, 1, 5]
        result = compare(tasks, 3, offered, trace=True)
        self.assertEqual(result["core_supply_weights"], (2, 1, 0))
        scale = result["energy_scale"]
        for method in result["methods"].values():
            for t, amount in enumerate(offered):
                shares = [Fraction(c["slots"][t]["offered"], scale) for c in method["cores"]]
                self.assertEqual(shares, [amount * Fraction(w, 3) for w in (2, 1, 0)])
                self.assertEqual(sum(shares), amount)
                self.assertTrue(all(c["slots"][t]["spill"] == 0 for c in method["cores"]))

    def test_zero_total_demand_splits_supply_equally(self):
        result = compare([Task("a", 1, 2, 0)], 2, [1, 1], capacity=2)
        self.assertEqual(result["core_supply_weights"], (1, 1))
        self.assertEqual(result["core_supply_weight_total"], 2)

    def test_demand_allocation_reports_insufficient_total_capacity(self):
        tasks = [Task("light", 1, 2, 1), Task("heavy", 1, 2, 5)]
        result = compare(tasks, 2, [20, 0], capacity=5, capacity_allocation="demand")
        self.assertEqual(result["status"], "NO_CAPACITY_ALLOCATION")
        self.assertEqual(result["task_to_core"], (0, 1))
        self.assertEqual(result["methods"], {})

    def test_release_cutoff_excludes_late_releases_and_keeps_full_trace(self):
        tasks = [Task("a", 1, 3, 1)]
        offered = [1] * 7
        default = compare(tasks, 1, offered)
        paired = compare(tasks, 1, offered, release_cutoff=3, trace=True)
        self.assertEqual(paired["release_cutoff"], 3)
        for name, method in paired["methods"].items():
            self.assertEqual(default["methods"][name]["jobs_total"], 2)
            self.assertEqual([(job["release"], job["deadline"]) for job in method["cores"][0]["jobs"]],
                             [(0, 3)])
            self.assertEqual(len(method["cores"][0]["slots"]), len(offered))
        with self.assertRaisesRegex(ValueError, "deadline within the horizon"):
            compare(tasks, 1, offered, release_cutoff=7)

    def test_isolated_shares_and_parallel_compute(self):
        tasks = [Task(str(i), 1, 1, cost) for i, cost in enumerate((1, 1, 2, 2))]
        result = compare(tasks, 4, [8], initial=4, capacity=8, trace=True,
                         capacity_allocation="equal", supply_allocation="equal")
        self.assertEqual(result["task_to_core"], (0, 1, 2, 3))
        for method in result["methods"].values():
            slots = [core["slots"][0] for core in method["cores"]]
            self.assertEqual([s["action"] for s in slots], ["COMPUTE"] * 2 + ["HARVEST"] * 2)
            self.assertEqual([s["before"] for s in slots], [1] * 4)
            self.assertEqual([s["after"] for s in slots], [0, 0, 2, 2])
            self.assertEqual(sum(c["foregone_energy"] for c in method["cores"]), 4)
            self.assertEqual(sum(c["spilled_energy"] for c in method["cores"]), 2)
            self.assertEqual(method["deadline_miss_rate"], 0.5)

    def test_fractional_shares_without_rounding_and_no_cpu_partition(self):
        result = compare([Task("a", 1, 1, Fraction(1, 4))], 4, [0], initial=1, trace=True)
        self.assertEqual(result["energy_scale"], 4)
        self.assertEqual(result["core_initial_energy"], 1)
        for method in result["methods"].values():
            self.assertTrue(method["wholepass"])
            self.assertEqual([c["jobs_total"] for c in method["cores"]], [1, 0, 0, 0])
        impossible = compare([Task(str(i), 2, 3, 0) for i in range(3)], 2, [0] * 3)
        self.assertEqual(impossible["status"], "NO_CPU_PARTITION")
        self.assertEqual(impossible["methods"], {})

    def test_partition_spreads_a_light_workload_across_available_cores(self):
        tasks = [Task(str(i), 1, 10, 1) for i in range(5)]
        self.assertEqual(partition_tasks(tasks, 4), (0, 1, 2, 3, 0))

    def test_cpu_partition_matches_exhaustive_small_cases(self):
        rng = random.Random(456)
        for _ in range(100):
            n = rng.randint(1, 6)
            m = rng.randint(1, 4)
            tasks = [Task(str(i), rng.randint(1, 6), 6, 0) for i in range(n)]
            expected = any(all(sum(t.C for t, k in zip(tasks, allocation) if k == c) <= 6
                               for c in range(m))
                           for allocation in itertools.product(range(m), repeat=n))
            self.assertEqual(partition_tasks(tasks, m) is not None, expected)

    def test_offline_ledger_matches_slotwise_simulation(self):
        rng = random.Random(693)
        for _ in range(300):
            cap = rng.randrange(12)
            initial = rng.randrange(cap + 1)
            supply = [rng.randrange(9) for _ in range(rng.randint(1, 31))]
            ledger = _OfflineLedger(supply, initial, cap)
            committed = {}
            for _ in range(30):
                t = rng.randrange(len(supply))
                if t in committed:
                    ledger.restore(t)
                    del committed[t]
                    continue
                cost = rng.randrange(16)
                proposed = committed.copy()
                proposed[t] = cost
                battery = initial
                for k, offered in enumerate(supply):
                    if k in proposed:
                        battery -= proposed[k]
                    else:
                        battery = min(cap, battery + offered)
                    if battery < 0:
                        break
                accepted = ledger.place(t, cost)
                self.assertEqual(accepted, battery >= 0, (supply, initial, cap, committed, t, cost))
                if accepted:
                    committed[t] = cost

    def test_random_trajectories_preserve_energy_and_job_accounting(self):
        rng = random.Random(315)
        for _ in range(100):
            cap = rng.randint(0, 20)
            initial = rng.randint(0, cap)
            h = [rng.randrange(12) for _ in range(36)]
            result = compare([Task("a", 1, 3, rng.randint(0, 3)),
                              Task("b", 3, 6, rng.randint(0, 3)),
                              Task("c", 2, 4, rng.randint(0, 3))],
                             2, h, initial=initial, capacity=cap, trace=True, capacity_allocation="equal")
            for name, method in result["methods"].items():
                totals = dict(captured=0, foregone=0)
                for core in method["cores"]:
                    self.assertEqual(core["final_energy"],
                                     core["initial_energy"] + core["captured_energy"]
                                     - core["spilled_energy"] - core["spent_energy"])
                    ran = [0] * len(core["jobs"])
                    for s in core["slots"]:
                        cap_units = result["core_capacity"]
                        self.assertGreaterEqual(s["after"], 0)
                        self.assertLessEqual(s["after"], cap_units)
                        if s["action"] == "COMPUTE":
                            self.assertEqual(s["spill"] + s["stored"], 0)
                            j = core["jobs"][s["job"]]
                            self.assertLessEqual(j["release"], s["t"])
                            self.assertLess(s["t"], j["deadline"])
                            ran[s["job"]] += 1
                        else:
                            self.assertEqual(s["spent"], 0)
                    for i, job in enumerate(core["jobs"]):
                        self.assertEqual(job["completion"] is None, job["remaining"] > 0)
                        if name == "CELEBI-OFFLINE" and job["remaining"]:
                            self.assertEqual(ran[i], 0)
                    totals["captured"] += core["captured_energy"]
                    totals["foregone"] += core["foregone_energy"]
                self.assertEqual(sum(totals.values()), result["energy_scale"] * sum(h))

    def test_cli_and_exclusive_output(self):
        root = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "input.json"
            target = Path(tmp) / "result.json"
            source.write_text(json.dumps(dict(processors=2, tasks=[
                dict(name="x", C=1, T=2, energy_per_slot="1/2")], harvest=[1, 0])))
            cmd = [sys.executable, str(root / "scripts/run_celebi_comparison.py"),
                   "--input", str(source), "--output", str(target), "--trace"]
            subprocess.run(cmd, check=True, capture_output=True)
            data = json.loads(target.read_text())
            self.assertEqual(data["core_supply_weights"], [1, 0])
            self.assertEqual(data["model"], "celebi-partitioned-exclusive-v1")
            self.assertEqual(set(data["methods"]), {"CELEBI-OFFLINE", "CELEBI-ONLINE"})
            self.assertNotEqual(subprocess.run(cmd, capture_output=True).returncode, 0)
            target.unlink()
            subprocess.run(cmd + ["--supply-allocation", "equal"], check=True, capture_output=True)
            self.assertEqual(json.loads(target.read_text())["core_supply_weights"], [1, 1])


if __name__ == "__main__":
    unittest.main()
