"""Partitioned Celebi-Offline and Celebi-Online, with exact energy accounting."""
from __future__ import annotations

from dataclasses import dataclass
from fractions import Fraction
from math import lcm
from typing import Iterable, Sequence

CAPACITY_ALLOCATIONS = ("equal", "demand")


@dataclass(frozen=True)
class Task:
    name: str
    C: int
    T: int
    energy_per_slot: int | Fraction


@dataclass(frozen=True)
class Job:
    task: int
    release: int
    deadline: int
    C: int
    cost: int


def _task_energy(value: int | Fraction) -> Fraction:
    if type(value) is int or isinstance(value, Fraction):
        return Fraction(value)
    raise ValueError("energy must be an integer or Fraction")


def partition_tasks(tasks: Sequence[Task], processors: int) -> tuple[int, ...] | None:
    """Place heavier tasks first on the least-loaded fitting core, with backtracking.

    With preemptible sequential tasks and D=T, a per-core CPU load <= 1 is
    sufficient for energy-free EDF. This step has no access to supply.
    """
    if type(processors) is not int or processors < 1 or not tasks:
        raise ValueError("positive processor count and a nonempty taskset required")
    if len({task.name for task in tasks}) != len(tasks):
        raise ValueError("task names must be unique")
    if any(not isinstance(task.name, str) or not task.name or type(task.C) is not int
           or type(task.T) is not int or not 0 < task.C <= task.T
           or _task_energy(task.energy_per_slot) < 0 for task in tasks):
        raise ValueError("expected named sequential periodic tasks with 0 < C <= T and nonnegative energy")
    weights = [Fraction(task.C, task.T) for task in tasks]
    order = sorted(range(len(tasks)), key=lambda i: (-weights[i], i))
    if sum(weights) > processors:
        return None
    loads = [Fraction(0)] * processors
    mapping = [-1] * len(tasks)
    impossible = set()

    def assign(position: int) -> bool:
        if position == len(order):
            return True
        state = (position, tuple(sorted(loads)))
        if state in impossible:
            return False
        i = order[position]
        seen = set()
        for core in sorted(range(processors), key=lambda c: (loads[c], c)):
            load = loads[core]
            if load in seen or load + weights[i] > 1:
                continue
            seen.add(load)
            loads[core] += weights[i]
            mapping[i] = core
            if assign(position + 1):
                return True
            loads[core] = load
        impossible.add(state)
        return False

    return tuple(mapping) if assign(0) else None


def demand_supply_shares(tasks: Sequence[Task], mapping: Sequence[int],
                         processors: int) -> tuple[Fraction, ...]:
    """Fixed shares based on average consumption, independent of future supply."""
    if type(processors) is not int or processors < 1:
        raise ValueError("positive processor count required")
    demand = [Fraction(0)] * processors
    for task, core in zip(tasks, mapping, strict=True):
        if type(core) is not int or not 0 <= core < processors:
            raise ValueError("task is assigned to an invalid core")
        cost = _task_energy(task.energy_per_slot)
        if cost < 0 or not 0 < task.C <= task.T:
            raise ValueError("expected periodic tasks with 0 < C <= T and nonnegative energy")
        demand[core] += cost * Fraction(task.C, task.T)
    total = sum(demand)
    if not total:
        return (Fraction(1, processors),) * processors
    return tuple(value / total for value in demand)


def demand_core_capacities(tasks: Sequence[Task], mapping: Sequence[int], processors: int,
                           capacity: int | Fraction, *, initial: int | Fraction = 0) -> tuple[Fraction, ...] | None:
    """Reserve each core's peak one-slot debit, then split remaining capacity by demand.

    The existing equal initial charge must also fit. Return None if the
    total capacity cannot meet these minimums on the given partition.
    """
    capacity, initial = _task_energy(capacity), _task_energy(initial)
    if type(processors) is not int or processors < 1 or not 0 <= initial <= capacity:
        raise ValueError("positive processor count and 0 <= initial <= capacity required")
    shares = demand_supply_shares(tasks, mapping, processors)
    minimums = [initial / processors] * processors
    for task, core in zip(tasks, mapping, strict=True):
        minimums[core] = max(minimums[core], _task_energy(task.energy_per_slot))
    remaining = capacity - sum(minimums)
    if remaining < 0:
        return None
    return tuple(minimum + remaining * share
                 for minimum, share in zip(minimums, shares, strict=True))


# An interval accepts x >= required and maps x to min(x + delta, ceiling).
# None denotes an impossible interval. The tree lets a trial edit check the
# entire committed battery trajectory in logarithmic time, including spill.
_Interval = tuple[int, int, int] | None


class _OfflineLedger:
    def __init__(self, supply: Sequence[int], initial: int, capacity: int):
        self.supply, self.initial, self.capacity = supply, initial, capacity
        self.size = 1 << (len(supply) - 1).bit_length()
        self.nodes: list[_Interval] = [(0, 0, capacity)] * (2 * self.size)
        for t, amount in enumerate(supply):
            self.nodes[self.size + t] = (0, amount, capacity)
        for i in range(self.size - 1, 0, -1):
            self._combine(i)

    def _combine(self, i: int) -> None:
        left, right = self.nodes[2 * i], self.nodes[2 * i + 1]
        if left is None or right is None or left[2] < right[0]:
            self.nodes[i] = None
            return
        required = max(left[0], right[0] - left[1])
        self.nodes[i] = (required, left[1] + right[1],
                         min(right[2], left[2] + right[1]))

    def _set(self, t: int, change: _Interval) -> None:
        i = self.size + t
        self.nodes[i] = change
        while i > 1:
            i //= 2
            self._combine(i)

    def restore(self, t: int) -> None:
        self._set(t, (0, self.supply[t], self.capacity))

    def place(self, t: int, cost: int) -> bool:
        self._set(t, (cost, -cost, self.capacity - cost) if cost <= self.capacity else None)
        root = self.nodes[1]
        if root is not None and root[0] <= self.initial:
            return True
        self.restore(t)
        return False


def _edf_key(job: Job) -> tuple[int, int, int]:
    return job.deadline, job.release, job.task


def offline_plan(jobs: Sequence[Job], supply: Sequence[int], initial: int,
                 capacity: int) -> list[int | None]:
    """Return the paper's two-pass offline reservations for a single core."""
    plan: list[int | None] = [None] * len(supply)
    if not jobs:
        return plan
    ledger = _OfflineLedger(supply, initial, capacity)
    # Mark zero-supply slots that already lack enough energy in the
    # harvest-only schedule. Subsequent computing can only reduce that energy.
    energy = initial
    min_cost = min(job.cost for job in jobs)
    free = []
    for h in supply:
        free.append(h == 0 and energy >= min_cost)
        energy = min(capacity, energy + h)

    def place_job(j: int, slots: Iterable[int]) -> bool:
        job = jobs[j]
        allocated = []
        for t in slots:
            if plan[t] is None and ledger.place(t, job.cost):
                allocated.append(t)
                if len(allocated) == job.C:
                    for unit in allocated:
                        plan[unit] = j
                    return True
        # Do not spend time or energy on a partially admitted offline job.
        for t in allocated:
            ledger.restore(t)
        return False

    edf = sorted(range(len(jobs)), key=lambda j: _edf_key(jobs[j]))
    pending = []
    for j in edf:
        job = jobs[j]
        if not place_job(j, (t for t in range(job.release, job.deadline) if free[t])):
            pending.append(j)
    for j in reversed(pending):
        job = jobs[j]
        harvest_slots = (
            t for t in range(job.deadline - 1, job.release - 1, -1) if supply[t]
        )
        place_job(j, harvest_slots)
    return plan


def _alap_plan(jobs: Sequence[Job], horizon: int) -> tuple[list[int | None], list[list[int]]]:
    plan: list[int | None] = [None] * horizon
    reservations: list[list[int]] = [[] for _ in jobs]
    # EDF in reversed time orders jobs by their original release, which is
    # the reversed deadline. Fill each job's window from its right edge.
    order = sorted(range(len(jobs)),
                   key=lambda j: (jobs[j].release, jobs[j].deadline, jobs[j].task), reverse=True)
    for j in order:
        job = jobs[j]
        slots = []
        for t in range(job.deadline - 1, job.release - 1, -1):
            if plan[t] is None:
                slots.append(t)
                if len(slots) == job.C:
                    for unit in slots:
                        plan[unit] = j
                    reservations[j] = slots
                    break
    return plan, reservations


@dataclass
class _ThresholdPeriod:
    minimum: int | None = None
    minimum_positive: int | None = None
    nop_slots: int = 0
    max_missed_energy_spent: int | None = None
    longest_miss: tuple[int, int] = (0, 0)  # (runtime, full energy demand)

    def observe(self, h: int, nop: bool) -> None:
        self.minimum = h if self.minimum is None else min(self.minimum, h)
        if h > 0:
            self.minimum_positive = h if self.minimum_positive is None else min(self.minimum_positive, h)
        self.nop_slots += int(nop)

    def miss(self, job: Job, *, executed: int) -> None:
        spent = executed * job.cost
        self.max_missed_energy_spent = max(self.max_missed_energy_spent or 0, spent)
        self.longest_miss = max(self.longest_miss, (job.C, job.C * job.cost))

    def updated(self, threshold: int, energy: int) -> int:
        if self.max_missed_energy_spent is None or self.minimum is None:
            return threshold
        runtime, demand = self.longest_miss
        rate = self.minimum_positive
        # A zero-supply slot is NOP, not a charging job. With no positive
        # rate, a positive demand cannot be charged in finite time.
        charging = (demand + rate - 1) // rate if rate else (0 if demand == 0 else None)
        if energy > self.max_missed_energy_spent + self.minimum or (
            charging is not None and self.nop_slots > runtime + charging
        ):
            return self.minimum
        return threshold


class OnlineCore:
    """A single-core online policy that receives only the current slot's supply."""

    def __init__(self, jobs: Sequence[Job], horizon: int, threshold: int, hyperperiod: int,
                 capacity: int | None = None):
        self.jobs = jobs
        self.threshold = threshold
        self.capacity = capacity
        self.hyperperiod = hyperperiod
        self.plan, self.reserved = _alap_plan(jobs, horizon)
        self.remaining = [job.C for job in jobs]
        self.deadlines: dict[int, list[int]] = {}
        self.releases: dict[int, list[int]] = {}
        for j, job in enumerate(jobs):
            self.deadlines.setdefault(job.deadline, []).append(j)
            self.releases.setdefault(job.release, []).append(j)
        self.active: set[int] = set()
        self.period = _ThresholdPeriod()

    def _unscheduled(self, t: int, battery: int) -> int | None:
        # Try earliest deadlines first. Future slots are counted for CPU
        # feasibility only: no future energy samples are available here.
        eligible = []
        for j in self.active:
            if self.reserved[j] or self.jobs[j].cost > battery:
                continue
            if self.remaining[j] > self.jobs[j].deadline - t:
                continue
            eligible.append(j)
        for j in sorted(eligible, key=lambda j: _edf_key(self.jobs[j])):
            available = 0
            for slot in range(t, self.jobs[j].deadline):
                if self.plan[slot] is None:
                    available += 1
                    if available == self.remaining[j]:
                        return j
        return None

    def pick(self, t: int, supply: int, battery: int) -> int | None:
        self.active.update(self.releases.get(t, ()))
        planned = self.plan[t]
        if planned is not None:
            if self.jobs[planned].cost <= battery:
                self.reserved[planned].pop()
                self.plan[t] = None
                return planned
            for slot in self.reserved[planned]:
                self.plan[slot] = None
            self.reserved[planned].clear()
            return self._unscheduled(t, battery)

        # Charging cannot add energy when the core starts the slot full.
        if supply > self.threshold and battery != self.capacity:
            return None
        candidates = [j for j in self.active if self.reserved[j] and self.jobs[j].cost <= battery]
        if not candidates:
            return None
        chosen = min(candidates, key=lambda j: (self.reserved[j][-1], _edf_key(self.jobs[j])))
        self.plan[self.reserved[chosen].pop()] = None
        return chosen

    def advance(self, t: int, ran: int | None, supply: int, battery_after: int) -> None:
        if ran is not None:
            self.remaining[ran] -= 1
            if self.remaining[ran] == 0:
                self.active.remove(ran)
        self.period.observe(supply, ran is None and supply == 0)
        for j in self.deadlines.get(t + 1, ()):
            if j in self.active:
                job = self.jobs[j]
                self.period.miss(job, executed=job.C - self.remaining[j])
                self.active.remove(j)
        if (t + 1) % self.hyperperiod == 0:
            self.threshold = self.period.updated(self.threshold, battery_after)
            self.period = _ThresholdPeriod()


def run_core(jobs: Sequence[Job], supply: Sequence[int], initial: int, capacity: int,
             *, online: bool, threshold: int, hyperperiod: int, trace: bool = False) -> dict:
    policy = OnlineCore(jobs, len(supply), threshold, hyperperiod, capacity) if online else None
    plan = None if online else offline_plan(jobs, supply, initial, capacity)
    battery, captured, spill, foregone, spent = initial, 0, 0, 0, 0
    count = [0] * len(jobs)
    completion: list[int | None] = [None] * len(jobs)
    timeline = []
    for t, h in enumerate(supply):
        rho = policy.threshold if policy else None
        job_id = policy.pick(t, h, battery) if policy else plan[t]
        before = battery
        stored = lost = debit = 0
        if job_id is None:
            stored = min(h, capacity - battery)
            lost = h - stored
            battery += stored
            captured += h
            spill += lost
        else:
            job = jobs[job_id]
            debit = job.cost
            if not (job.release <= t < job.deadline and count[job_id] < job.C and debit <= battery):
                raise RuntimeError("infeasible Celebi dispatch")
            battery -= debit
            spent += debit
            foregone += h
            count[job_id] += 1
            if count[job_id] == job.C:
                completion[job_id] = t + 1
        if policy:
            policy.advance(t, job_id, h, battery)
        if trace:
            timeline.append(dict(t=t, action="COMPUTE" if job_id is not None else "HARVEST" if h else "NOP",
                                 job=job_id, offered=h, before=before, after=battery,
                                 stored=stored, spill=lost, spent=debit, threshold=rho))

    records = [dict(task=job.task, release=job.release, deadline=job.deadline,
                    completion=completion[j], remaining=job.C - count[j]) for j, job in enumerate(jobs)]
    misses = sorted((record for record in records if record["remaining"]),
                    key=lambda r: (r["deadline"], r["task"], r["release"]))
    return dict(jobs=records, jobs_total=len(jobs), completed_jobs=len(jobs) - len(misses),
                deadline_misses=len(misses), first_deadline_miss=misses[0] if misses else None,
                initial_energy=initial, final_energy=battery,
                captured_energy=captured, spilled_energy=spill, foregone_energy=foregone,
                spent_energy=spent, final_threshold=policy.threshold if policy else None,
                **({"slots": timeline} if trace else {}))


def compare(tasks: Sequence[Task], processors: int, harvest: Sequence[int | Fraction],
            *, initial: int | Fraction = 0, capacity: int | Fraction | None = None,
            threshold: int | Fraction = 1, trace: bool = False,
            release_cutoff: int | None = None, capacity_allocation: str = "demand",
            supply_allocation: str = "demand") -> dict:
    """Run both variants on one fixed partition with an optional release cutoff."""
    if capacity_allocation not in CAPACITY_ALLOCATIONS:
        raise ValueError(f"unknown capacity allocation {capacity_allocation!r}")
    if supply_allocation not in ("equal", "demand"):
        raise ValueError(f"unknown supply allocation {supply_allocation!r}")
    mapping = partition_tasks(tasks, processors)
    offered = tuple(map(_task_energy, harvest))
    initial, threshold = _task_energy(initial), _task_energy(threshold)
    battery_limit = initial + sum(offered) if capacity is None else _task_energy(capacity)
    if not offered or not 0 <= initial <= battery_limit or threshold < 0 or any(h < 0 for h in offered):
        raise ValueError("nonempty nonnegative supply, 0 <= initial <= capacity, and threshold >= 0 required")
    horizon = len(offered)
    if horizon < max(task.T for task in tasks):
        raise ValueError("observation horizon must include at least one full period of every task")
    if release_cutoff is not None and (
        type(release_cutoff) is not int or not 0 < release_cutoff <= horizon
        or any(((release_cutoff - 1) // t.T + 1) * t.T > horizon for t in tasks)
    ):
        raise ValueError("release cutoff must leave every released job's deadline within the horizon")
    allocation = capacity_allocation if capacity is not None else supply_allocation
    result = dict(model="celebi-partitioned-exclusive-v1", processors=processors, horizon=horizon,
                  tasks=[task.name for task in tasks], task_to_core=mapping, capacity_allocation=allocation,
                  supply_allocation=supply_allocation)
    if release_cutoff is not None:
        result["release_cutoff"] = release_cutoff
    if mapping is None:
        return dict(result, status="NO_CPU_PARTITION", methods={})

    shares = (demand_supply_shares(tasks, mapping, processors) if supply_allocation == "demand"
              else (Fraction(1, processors),) * processors)
    start = initial / processors
    if capacity is None:
        # A nonbinding upper bound for each private battery.
        total_supply = sum(offered)
        capacities = tuple(start + total_supply * share for share in shares)
    elif allocation == "demand":
        capacities = demand_core_capacities(tasks, mapping, processors, battery_limit, initial=initial)
        if capacities is None:
            return dict(result, status="NO_CAPACITY_ALLOCATION", methods={})
    else:
        capacities = (battery_limit / processors,) * processors

    costs = tuple(_task_energy(task.energy_per_slot) for task in tasks)
    share_scale = lcm(*(share.denominator for share in shares))
    supply_units = tuple(h / share_scale for h in offered)
    scale = lcm(*(h.denominator for h in supply_units),
                *(x.denominator for x in (*costs, *capacities, start, threshold)))

    def units(x: Fraction) -> int:
        return x.numerator * (scale // x.denominator)

    base_supply = tuple(map(units, supply_units))
    weights = tuple(int(share * share_scale) for share in shares)
    core_supplies = [tuple(h * weight for h in base_supply) for weight in weights]
    core_capacities = tuple(map(units, capacities))
    by_core = [[] for _ in range(processors)]
    periods = [[] for _ in range(processors)]
    for i, task in enumerate(tasks):
        core = mapping[i]
        periods[core].append(task.T)
        release_end = horizon - task.T + 1 if release_cutoff is None else release_cutoff
        for r in range(0, release_end, task.T):
            by_core[core].append(Job(i, r, r + task.T, task.C, units(costs[i])))

    methods = {}
    for name, online in (("CELEBI-OFFLINE", False), ("CELEBI-ONLINE", True)):
        cores = [run_core(jobs, core_supplies[core], units(start), core_capacities[core], online=online,
                          threshold=units(threshold), hyperperiod=lcm(*periods[core]),
                          trace=trace) for core, jobs in enumerate(by_core)]
        total = sum(core["jobs_total"] for core in cores)
        missed = sum(core["deadline_misses"] for core in cores)
        first = min((core["first_deadline_miss"] for core in cores if core["first_deadline_miss"]),
                    key=lambda r: (r["deadline"], r["task"], r["release"]), default=None)
        methods[name] = dict(jobs_total=total, completed_jobs=total - missed,
                             deadline_misses=missed, deadline_miss_rate=missed / total,
                             wholepass=missed == 0, first_deadline_miss=first, cores=cores)
    return dict(result, status="EVALUATED", energy_scale=scale, core_initial_energy=units(start),
                core_capacity=core_capacities[0] if len(set(core_capacities)) == 1 else None,
                core_supply_weights=weights, core_supply_weight_total=share_scale,
                core_capacities=core_capacities, core_initial_threshold=units(threshold),
                capacity_limited=capacity is not None, methods=methods)
