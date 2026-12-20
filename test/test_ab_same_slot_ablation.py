"""Small exact witnesses and regression checks for the same-slot ablation suite."""
import json
import tempfile
import unittest
from pathlib import Path

from experiments.same_slot import ab_rta as ab, campaign as c


def case(rows, cores, beta):
    old = c.frozen_data().make_case("ablation", rows, cores, beta, release_floor=0)
    return c.convert(old)


class AblationTests(unittest.TestCase):
    def test_deadline_endpoint_is_not_the_minimum(self):
        e = ab.SameSlotEngine([ab.Task("a", 1, 4, 4, 1)], 1, list(range(5)), 0, ((4,4),))
        try:
            self.assertIsNotNone(e.window(0, 1, 4))
            self.assertEqual(e.full_candidate(0)["R"], 1)
        finally:
            e.clear()

    def test_section_62(self):
        rows = [(1,4,5,3), (2,5,7,1), (1,7,9,2)]
        tasks = [ab.Task(str(i), *row) for i,row in enumerate(rows)]
        beta = [4*(i//2) for i in range(8)]
        x = ab.least_certificate(tasks, 2, beta)["certificate"]["profile"]
        self.assertEqual(x, ((2,2),(2,4),(4,4)))
        for p, flags in [(x, [True]*3), (((4,4),(5,5),(7,7)), [True,False,True])]:
            e = ab.SameSlotEngine(tasks, 2, beta, 0, p)
            try:
                self.assertEqual([e.window(i,r[0],r[1]) is not None
                                  for i,r in enumerate(rows)], flags)
            finally:
                e.clear()

    def test_switches_and_full_equivalence(self):
        self.assertEqual(c.METHODS["sensitivity"][1], ("analytic","translated_seq"))
        self.assertEqual(c.METHODS["ablation"], ("latest", ab.ABLATIONS))
        for tight in (True, False):
            for data, mode, ref, loose in [
                (case([(1,4,5,3),(2,5,7,1),(1,4 if tight else 7,9,2)],
                      2,[4*(i//2) for i in range(8)]),"no_shared_budget",[2,4,4],[2,4,5]),
                (case([(4,5,7,2),(2,4 if tight else 8,8,4),(4,10,10,2)],
                      3,list(range(0,44,4))),"no_first_cuts",[4,4,8],[4,5,8])]:
                results = {k:c.evaluate(data,k) for k in ab.ABLATIONS}
                self.assertEqual(results["full"]["response_bounds"], ref)
                self.assertEqual(results[mode]["response_bounds"], None if tight else loose)
                self.assertEqual(results["completion_only"]["first_bounds"],
                                 results["completion_only"]["response_bounds"])
                primary = c.evaluate(data,"RTA-AB-ANA")
                for key in ("status","first_bounds","response_bounds"):
                    self.assertEqual(results["full"][key],primary[key])

    def test_work_and_supply(self):
        tasks = [ab.Task("a", 3, 7, 8, 1)]
        for mode in ab.ABLATIONS:
            e = ab._engine(tasks, 1, list(range(8)), 0, ((1,7),), mode)
            try:
                self.assertIs(type(e).witness, ab.SameSlotEngine.witness)
                self.assertIs(type(e).charging_requirement, ab.SameSlotEngine.charging_requirement)
                self.assertIs(type(e).progress_requirements, ab.SameSlotEngine.progress_requirements)
                self.assertEqual(e.first_work, mode not in ("no_first_work","completion_only"))
                self.assertEqual(e.first_cuts, mode not in ("no_first_cuts","completion_only"))
                self.assertEqual(e.shared_budget, mode != "no_shared_budget")
                self.assertEqual(e.work(0,7), 6 if mode in ("no_first_work","completion_only") else 5)
                self.assertIsNotNone(e.window(0,1,1))
            finally:
                e.clear()

    def test_mode_and_persisted_proof(self):
        data = case([(1,3,3,1)],1,[0,1,2,3])
        row = c.execute(data,"full",10)
        self.assertEqual(row["status"],"CERTIFIED")
        with self.assertRaises(ValueError):
            c.validate_formal_result(data,"no_first_work",row)
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)/"results.jsonl"
            p.write_text(json.dumps(row)+"\n")
            self.assertEqual(len(c.checked_rows(p,[data],ab.ABLATIONS)),1)
            row["result"]["certificate"]["details"][0]["full"]["R"] = 2
            row.pop("row_sha256")
            row["row_sha256"] = c.digest(row)
            p.write_text(json.dumps(row)+"\n")
            with self.assertRaises(ValueError):
                c.checked_rows(p,[data],ab.ABLATIONS)
        data["model"]["harvest_order"] = "DEBIT_BEFORE_HARVEST"
        with self.assertRaises(ValueError):
            c.evaluate(data,"full")

if __name__ == "__main__":
    unittest.main()
