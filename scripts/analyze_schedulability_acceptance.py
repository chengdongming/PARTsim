#!/usr/bin/env python3
"""Summarize schedulability test acceptance against paired exact verdicts."""

import argparse
from collections import Counter, defaultdict
import csv
import io
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from experiments.pipeline.result_writer import atomic_write_text


GROUP_FIELDS = ("model", "uc", "ue", "method")
CASE_FIELDS = (*GROUP_FIELDS, "case_id")
OUTPUT_FIELDS = (*GROUP_FIELDS, "sample_count", "accepted_count",
                 "exact_schedulable_count", "acceptance_ratio")


def read_verdicts(path, verdict_field):
    verdicts = {}
    with path.open(encoding="utf-8") as stream:
        for line_no, line in enumerate(stream, start=1):
            if not line.strip():
                continue
            try:
                row = json.loads(line)
            except json.JSONDecodeError as exc:
                raise ValueError(f"{path}:{line_no}: {exc.msg}") from exc
            if not isinstance(row, dict):
                raise ValueError(f"{path}:{line_no}: expected a JSON object")
            identity = tuple(row.get(field) for field in CASE_FIELDS)
            if any(not isinstance(value, str) or not value.strip() for value in identity):
                raise ValueError(f"{path}:{line_no}: required identifiers {', '.join(CASE_FIELDS)}")
            if row["uc"] == "all" or row["ue"] == "all":
                raise ValueError(f"{path}:{line_no}: expected individual load values")
            if identity in verdicts:
                raise ValueError(f"{path}:{line_no}: duplicate case {identity}")
            verdict = row.get(verdict_field)
            if type(verdict) is not bool:
                raise ValueError(f"{path}:{line_no}: unresolved or missing {verdict_field}; expected true or false")
            verdicts[identity] = verdict
    if not verdicts:
        raise ValueError(f"{path}: no verdicts")
    return verdicts


def summarize(tested, exact):
    missing = tested.keys() - exact.keys()
    unmatched = exact.keys() - tested.keys()
    if missing or unmatched:
        raise ValueError(f"Case sets differ: {len(missing)} missing exact verdicts, "
                         f"{len(unmatched)} missing test verdicts")

    counts = defaultdict(Counter)
    reference_cases = {}
    for identity, accepted in tested.items():
        model, uc, ue, method, case_id = identity
        schedulable = exact[identity]
        cell = (model, uc, ue)
        reference_cell, reference_verdict = reference_cases.setdefault(case_id, (cell, schedulable))
        if reference_cell != cell:
            raise ValueError(f"Conflicting load cells for case {case_id}: {reference_cell} and {cell}")
        if reference_verdict != schedulable:
            raise ValueError(f"Conflicting exact verdicts for case {case_id}")
        if accepted and not schedulable:
            raise ValueError(f"Test accepted a case rejected by the exact check: {identity}")

        cell_groups = ((model, uc, ue, method), (model, uc, "all", method),
                       (model, "all", "all", method))
        for group in cell_groups:
            counts[group].update(sample_count=1, accepted_count=int(accepted),
                                 exact_schedulable_count=int(schedulable))

    result = []
    for group, count in sorted(counts.items()):
        exact_count = count["exact_schedulable_count"]
        accepted_count = count["accepted_count"]
        result.append(dict(zip(GROUP_FIELDS, group, strict=True), **count,
                           acceptance_ratio=accepted_count / exact_count if exact_count else None))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--test-results", type=Path, required=True, help="candidate test verdicts in JSONL")
    parser.add_argument("--exact-results", type=Path, required=True, help="paired exact verdicts in JSONL")
    parser.add_argument("--output", type=Path, required=True, help="acceptance-rate CSV")
    args = parser.parse_args()
    if args.output.resolve() in (args.test_results.resolve(), args.exact_results.resolve()):
        parser.error("use an output path distinct from the input files")
    try:
        tested = read_verdicts(args.test_results, "test_accepted")
        exact = read_verdicts(args.exact_results, "exact_schedulable")
        report = summarize(tested, exact)
        stream = io.StringIO(newline="")
        writer = csv.DictWriter(stream, fieldnames=OUTPUT_FIELDS)
        writer.writeheader()
        writer.writerows(report)
        atomic_write_text(args.output, stream.getvalue())
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
