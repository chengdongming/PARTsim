"""GLOBAL-AB reference from experiments/hearts/replay.py at 304f94a9f3ad.
Only the workload model, online schedule and independent evaluation are needed.
"""
from __future__ import annotations

from dataclasses import dataclass
from fractions import Fraction
from math import lcm
from typing import Sequence


@dataclass(frozen=True)
class Task:
    name: str
    C: int
    T: int
    energy: Fraction
    # Position in the task sequence is the fixed priority, highest first.


@dataclass(frozen=True)
class Job:
    task: int
    release: int
    deadline: int


@dataclass(frozen=True)
class Workload:
    tasks: tuple[Task, ...]
    processors: int
    harvest: tuple[int, ...]
    initial: int
    capacity: int
    cost: tuple[int, ...]
    scale: int
    jobs: tuple[Job, ...]
    by_task: tuple[tuple[int, ...], ...]
    release_cutoff: int

    @property
    def horizon(self) -> int:
        return len(self.harvest)

    @classmethod
    def create(cls, tasks: Sequence[Task], processors: int,
               harvest: Sequence[Fraction], initial: Fraction,
               capacity: Fraction, *, release_cutoff: int | None = None) -> Workload:
        tasks = tuple(tasks)
        if not tasks or processors < 1 or any(not 0 < t.C <= t.T for t in tasks):
            raise ValueError("positive processors and implicit-deadline sequential tasks required")
        if len({t.name for t in tasks}) != len(tasks):
            raise ValueError("task names must be unique")
        if any(a.T > b.T for a, b in zip(tasks, tasks[1:])):
            raise ValueError("tasks must be in RM priority order")
        harvest = tuple(map(Fraction, harvest))
        initial, capacity = Fraction(initial), Fraction(capacity)
        energy = tuple(Fraction(t.energy) for t in tasks)
        if not 0 <= initial <= capacity or any(x < 0 for x in (*energy, *harvest)):
            raise ValueError("invalid energy inputs")
        cutoff = len(harvest) - max(t.T for t in tasks) if release_cutoff is None else release_cutoff
        if not 0 < cutoff <= len(harvest) or any(
            ((cutoff - 1) // t.T) * t.T + t.T >= len(harvest) for t in tasks
        ):
            raise ValueError("all released jobs must have deadlines strictly before the horizon")
        scale = lcm(*(x.denominator for x in (initial, capacity, *energy, *harvest)))

        def integer(x: Fraction) -> int:
            return x.numerator * (scale // x.denominator)

        jobs, by_task = [], []
        for i, task in enumerate(tasks):
            indices = []
            for release in range(0, cutoff, task.T):
                indices.append(len(jobs))
                jobs.append(Job(i, release, release + task.T))
            by_task.append(tuple(indices))
        return cls(tasks, processors, tuple(map(integer, harvest)), integer(initial),
                   integer(capacity), tuple(map(integer, energy)), scale, tuple(jobs),
                   tuple(by_task), cutoff)


def online_plan(work: Workload, *, blocking: bool,
                mapping: tuple[int, ...] | None = None) -> list[list[int]]:
    """Global RM or partitioned RM, with one shared battery.

    Partitioned AB selects the highest-priority ready job on each core,
    sorts those heads by global priority, and applies the same AB prefix rule.
    A lower-priority job cannot bypass its local head.
    """
    release_at: dict[int, list[int]] = {}
    for j, job in enumerate(work.jobs):
        release_at.setdefault(job.release, []).append(j)
    active: dict[int, int] = {}
    remain = [work.tasks[j.task].C for j in work.jobs]
    battery = work.initial
    slots = []
    for s, h in enumerate(work.harvest):
        active = {i: j for i, j in active.items() if work.jobs[j].deadline > s and remain[j]}
        for j in release_at.get(s, ()):
            active[work.jobs[j].task] = j
        candidates = []
        seen = set()
        for i in sorted(active):
            if mapping is not None:
                core = mapping[i]
                if core in seen:
                    continue
                seen.add(core)
            candidates.append(active[i])
        available = battery + h
        selected = []
        for j in candidates:
            if len(selected) == work.processors:
                break
            cost = work.cost[work.jobs[j].task]
            if cost > available:
                if blocking:
                    break
                continue
            available -= cost
            remain[j] -= 1
            selected.append(j)
        slots.append(selected)
        battery = min(work.capacity, available)
    return slots


def evaluate(work: Workload, slots: Sequence[Sequence[int]],
             mapping: tuple[int, ...] | None = None, *, details: bool = False) -> dict:
    """Independent validation and metrics for a complete execution trajectory."""
    if len(slots) != work.horizon:
        raise ValueError("trajectory length mismatch")
    executed = [0] * len(work.jobs)
    completion: dict[int, int] = {}
    battery = work.initial
    consumed = spilled = 0
    first_miss = None
    trace = [] if details else None
    for s, slot in enumerate(slots):
        if len(slot) > work.processors or len(set(slot)) != len(slot):
            raise ValueError("processor capacity violation")
        cores, tasks = set(), set()
        used = 0
        for j in slot:
            if not 0 <= j < len(work.jobs):
                raise ValueError("unknown job")
            job = work.jobs[j]
            i = job.task
            if not job.release <= s < job.deadline or i in tasks:
                raise ValueError("job outside release/deadline or parallel execution")
            tasks.add(i)
            if mapping is not None:
                if not 0 <= mapping[i] < work.processors or mapping[i] in cores:
                    raise ValueError("dedicated/partitioned core collision")
                cores.add(mapping[i])
            executed[j] += 1
            if executed[j] > work.tasks[i].C:
                raise ValueError("job executed beyond demand")
            if executed[j] == work.tasks[i].C:
                completion[j] = s + 1
            used += work.cost[i]
        surplus = battery + work.harvest[s] - used
        if surplus < 0:
            raise ValueError("energy overdraw")
        spill = max(0, surplus - work.capacity)
        battery = surplus - spill
        consumed += used
        spilled += spill
        if trace is not None:
            trace.append({"tick": s, "jobs": list(slot), "battery": battery, "spill": spill})
    offered = sum(work.harvest)
    if work.initial + offered != consumed + spilled + battery:
        raise ValueError("energy conservation violated")
    misses = [j for j in range(len(work.jobs)) if j not in completion]
    if misses:
        j = min(misses, key=lambda n: (work.jobs[n].deadline, work.jobs[n].task))
        first_miss = {"time": work.jobs[j].deadline, "task": work.tasks[work.jobs[j].task].name,
                      "remaining": work.tasks[work.jobs[j].task].C - executed[j]}
    responses = [finish - work.jobs[j].release for j, finish in completion.items()]

    def joules(value: int) -> str:
        return str(Fraction(value, work.scale))

    result = dict(wholepass=not misses, failure_reason="DEADLINE_MISS" if misses else None,
                  jobs_total=len(work.jobs), deadline_misses=len(misses),
                  deadline_miss_rate=len(misses) / len(work.jobs),
                  completed_jobs=len(completion),
                  mean_response=sum(responses) / len(responses) if responses else None,
                  first_miss=first_miss, offered_j=joules(offered), consumed_j=joules(consumed),
                  spilled_j=joules(spilled), final_battery_j=joules(battery))
    if trace is not None:
        result["trace"] = trace
    return result


def replay(work: Workload) -> dict:
    return evaluate(work, online_plan(work, blocking=True), details=True)
