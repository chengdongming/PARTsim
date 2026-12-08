import csv
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

from scripts.analyze_schedulability_acceptance import read_verdicts, summarize


SCRIPT = Path(__file__).resolve().parents[1] / "scripts/analyze_schedulability_acceptance.py"


def case(case_id, ue="1/10"):
    return ("synthetic", "3/10", ue, "test-ab", case_id)


class AcceptanceStatisticsTests(unittest.TestCase):
    def test_divides_by_exact_acceptances_and_pools_counts(self):
        first, second, rejected = map(case, ("first", "second", "rejected"))
        other = case("other-load", ue="1/5")
        zero = case("zero", ue="3/10")
        tested = {first: True, second: False, rejected: False, other: True, zero: False}
        exact = {zero: False, other: True, rejected: False, second: True, first: True}
        rows = {(row["uc"], row["ue"]): row for row in summarize(tested, exact)}
        self.assertEqual(len(rows), 5)
        first_cell = rows["3/10", "1/10"]
        self.assertEqual(first_cell["sample_count"], 3)
        self.assertEqual(first_cell["accepted_count"], 1)
        self.assertEqual(first_cell["exact_schedulable_count"], 2)
        self.assertEqual(first_cell["acceptance_ratio"], 1 / 2)
        self.assertEqual(rows["3/10", "all"]["acceptance_ratio"], 2 / 3)
        self.assertEqual(rows["all", "all"]["acceptance_ratio"], 2 / 3)
        self.assertIsNone(rows["3/10", "3/10"]["acceptance_ratio"])

    def test_rejects_incomplete_pairs_and_contradictions(self):
        first = case("first")
        with self.assertRaisesRegex(ValueError, "missing exact verdicts"):
            summarize({first: False}, {})
        with self.assertRaisesRegex(ValueError, "missing test verdicts"):
            summarize({}, {first: True})
        with self.assertRaisesRegex(ValueError, "rejected by the exact check"):
            summarize({first: True}, {first: False})

    def test_same_case_can_use_multiple_tests_with_one_exact_verdict(self):
        first = case("shared")
        second = (*first[:3], "other-test", first[-1])
        tested = {first: True, second: False}
        rows = summarize(tested, {first: True, second: True})
        overall = {row["method"]: row["acceptance_ratio"] for row in rows if row["uc"] == "all"}
        self.assertEqual(overall, {"test-ab": 1, "other-test": 0})
        with self.assertRaisesRegex(ValueError, "Conflicting exact verdicts"):
            summarize(tested, {first: True, second: False})

    def test_rejects_same_case_in_multiple_load_cells(self):
        verdicts = {case("repeated"): True, case("repeated", ue="1/5"): True}
        with self.assertRaisesRegex(ValueError, "Conflicting load cells"):
            summarize(verdicts, verdicts)

    def test_rejects_replay_and_unresolved_or_duplicate_verdicts(self):
        fields = dict(model="synthetic", uc="3/10", ue="1/10", method="test-ab", case_id="a")
        with TemporaryDirectory() as directory:
            path = Path(directory) / "input.jsonl"
            path.write_text(json.dumps(dict(fields, wholepass=True)) + "\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "missing test_accepted"):
                read_verdicts(path, "test_accepted")
            path.write_text(json.dumps(dict(fields, exact_schedulable=None)) + "\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "missing exact_schedulable"):
                read_verdicts(path, "exact_schedulable")
            path.write_text((json.dumps(dict(fields, exact_schedulable=True)) + "\n") * 2, encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "duplicate case"):
                read_verdicts(path, "exact_schedulable")

    def test_cli_writes_blank_ratio_for_zero_exact_count(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            tested, exact, output = (root / name for name in ("tests.jsonl", "exact.jsonl", "acceptance.csv"))
            fields = dict(model="synthetic", uc="3/10", ue="1/10", method="test-ab", case_id="a")
            tested.write_text(json.dumps(dict(fields, test_accepted=False)) + "\n", encoding="utf-8")
            exact.write_text(json.dumps(dict(fields, exact_schedulable=False)) + "\n", encoding="utf-8")
            subprocess.run([sys.executable, str(SCRIPT), "--test-results", str(tested),
                            "--exact-results", str(exact), "--output", str(output)], check=True)
            with output.open(newline="", encoding="utf-8") as file:
                rows = list(csv.DictReader(file))
            self.assertEqual(len(rows), 3)
            self.assertTrue(all(row["exact_schedulable_count"] == "0" and row["acceptance_ratio"] == ""
                                for row in rows))
