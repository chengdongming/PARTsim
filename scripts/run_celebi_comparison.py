#!/usr/bin/env python3
"""Replay both partitioned Celebi algorithms on a periodic workload and energy trace."""
from __future__ import annotations

import argparse
from fractions import Fraction
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from experiments.celebi.replay import CAPACITY_ALLOCATIONS, Task, compare


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, required=True, help="workload and total harvest JSON")
    parser.add_argument("--output", type=Path, required=True, help="new output JSON path")
    parser.add_argument("--trace", action="store_true", help="include each core's slot decisions")
    parser.add_argument("--capacity-allocation", choices=CAPACITY_ALLOCATIONS, default="demand",
                        help="partition a finite total battery by demand or equally")
    parser.add_argument("--supply-allocation", choices=("demand", "equal"), default="demand",
                        help="split each slot's offered energy by average demand or equally")
    args = parser.parse_args()
    try:
        data = json.loads(args.input.read_text(encoding="utf-8"), parse_float=Fraction)
        if not isinstance(data, dict):
            raise ValueError("expected a JSON object")
        expected = {"processors", "tasks", "harvest", "initial_energy", "battery_capacity",
                    "threshold", "release_cutoff"}
        if unknown := data.keys() - expected:
            raise ValueError(f"unexpected input fields: {', '.join(sorted(unknown))}")

        def amount(value):
            if type(value) is int or isinstance(value, (str, Fraction)):
                return Fraction(value)
            raise ValueError("expected an exact nonnegative energy quantity")

        tasks = [Task(t["name"], t["C"], t["T"], amount(t["energy_per_slot"]))
                 for t in data["tasks"]]
        if any(t.keys() != {"name", "C", "T", "energy_per_slot"} for t in data["tasks"]):
            raise ValueError("task fields must be name, C, T, and energy_per_slot (D=T)")
        capacity = data.get("battery_capacity")
        result = compare(tasks, data["processors"], [amount(h) for h in data["harvest"]],
                         initial=amount(data.get("initial_energy", 0)),
                         capacity=None if capacity is None else amount(capacity),
                         threshold=amount(data.get("threshold", 1)), trace=args.trace,
                         release_cutoff=data.get("release_cutoff"), capacity_allocation=args.capacity_allocation,
                         supply_allocation=args.supply_allocation)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        with args.output.open("x", encoding="utf-8") as out:
            json.dump(result, out, indent=2)
            out.write("\n")
    except (ValueError, ZeroDivisionError, TypeError, KeyError, OSError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
