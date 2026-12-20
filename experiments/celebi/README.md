# Partitioned Celebi-Offline and Celebi-Online

This replay extends Islam and Nirjon, [RTAS 2020](https://doi.org/10.1109/RTAS48715.2020.00-14),
Sections VI–VII, by running independent copies of each single-core scheduler.
Both variants receive the same CPU-only, static partition. Tasks are
sequential, periodic, synchronous, and use implicit deadlines (`D = T`).
Each core schedules at most one released job per slot. Jobs can be preempted
on slot boundaries and can never migrate.

Initial energy is split equally. Both schedulers split every slot's offered
energy in proportion to the average consumption of tasks on each core.
These fixed weights are computed after partitioning, before the replay.
A core with no demand gets zero when any core has positive demand.
If total demand is zero, every core gets an equal share.
With finite storage, both entry points default to demand-based capacities.
First reserve enough
capacity on each core for its most expensive execution slot and its
initial charge, taking the larger of these requirements. Allocate the
rest in proportion to each core's total average demand
`sum(C * energy_per_slot / T)`. When all demands are zero, divide storage
equally. The capacities sum to the requested total.
The task energy costs and per-core threshold do not get divided. A core
either pays for computation from its own pre-slot battery, or harvests its
share for the next slot (NOP when the offered share is zero). There is no
transfer of battery charge, unused supply, or overflow between cores.
One core can compute while another harvests. When the battery capacity
is omitted, storage is effectively unlimited for the replay, matching the
paper's sufficiently large storage assumption.

## Run a paired replay

```sh
python scripts/run_celebi_comparison.py --input workload.json --output results/celebi.json --trace
```

Use `--supply-allocation equal` to split each slot's supply equally.
Use `--capacity-allocation equal` as well for the equal-capacity baseline.
The Python keywords are `supply_allocation` and `capacity_allocation`.
The per-core offered fraction is `core_supply_weights[i] / core_supply_weight_total`.

Example workload with four cores and two periodic tasks:

```json
{
  "processors": 4,
  "tasks": [
    {"name": "t1", "C": 1, "T": 3, "energy_per_slot": "1/2"},
    {"name": "t2", "C": 2, "T": 4, "energy_per_slot": 1}
  ],
  "harvest": [4, 0, 4, 0, 4, 0],
  "initial_energy": 0,
  "battery_capacity": 16,
  "threshold": 1
}
```

`harvest` is the total environment trace, before splitting it into shares.
Energy quantities accept integers, decimals, or fraction strings. Results
use exact integer energy units, which can be divided by `energy_scale`
to recover input units. `threshold` is the initial **per-core** threshold,
defaulting to 1 (the paper's Fig. 5 value). Each job's execution window is
`[release, deadline)`. By default the replay includes jobs with deadlines
within the trace, including jobs due at its final boundary. To match an
external experiment, pass an integer `release_cutoff` in the input JSON.
Every release must occur before that cutoff and every released job's
deadline must fit within the trace. The full energy trace is still replayed.

Output contains the fixed task-to-core map, both per-job and taskset-level
deadline results, the capacity allocation, and `core_capacities` in
core order. The scalar `core_capacity` is available when all capacities
are equal. `captured_energy` is
gross harvest in harvesting slots and includes `spilled_energy`.
`foregone_energy` is the offered share forgone in computing slots.
`--trace` also records each slot's action, battery and threshold.
`NO_CPU_PARTITION` means that no static partition satisfies the energy-free
EDF utilization limit; neither Celebi method is run for that workload.
`NO_CAPACITY_ALLOCATION` means that the total battery under the demand
rule is smaller than the sum of the per-core minimums.

## Algorithm decisions

- CPU partitioning packs tasks in descending `C/T` order, tries the
  least-loaded fitting core first, and backtracks when needed. Core number and
  input task order resolve ties. The search never consults the energy trace.
  Spreading CPU load also avoids wasting private energy shares on empty cores
  when there are at least as many tasks as cores.
- Offline uses the complete assigned supply trace. It initially reserves all
  positive supply for harvest, marks unaffordable zero-supply slots, and
  admits complete jobs in EDF order in the remaining zero-supply slots. For
  the jobs still pending it proceeds by decreasing deadline, trying
  positive-supply slots from latest to earliest. A trial must leave all later
  committed debits feasible. A job remains unassigned if the trial falls short
  of its full execution demand, and the trial is rolled back. The approximate
  schedulability conditions in the paper are implemented as direct time and
  energy checks on the reservations.
- Online uses a CPU-only ALAP reservation table computed by EDF in reversed
  time. This gives jobs with later releases first choice of slots within
  their windows. A due reservation takes precedence when its slot is
  affordable. If it cannot be paid, the
  job's reservations are released and the core checks affordable
  unscheduled jobs in EDF order against free time up to their deadlines.
  On an unreserved slot, the core can run an affordable ready job early
  when supply is at or below the threshold. Our extension also allows
  early execution above the threshold if the battery is already full
  at the start of the slot. Execution still forfeits that slot's supply. The earliest
  such reservation is used and consumed. If no early reservation fits, the
  core harvests, or does NOP when the share is zero. Remaining work drops at
  its deadline. The online decision receives only the current supply and
  battery state, while ALAP uses the known periodic task parameters.
- EDF orders by deadline, then release time, then input task order. The
  offline backward pass reverses that order. ALAP orders by release, then
  deadline, then input task order, all descending. Threshold updates use each
  core's own hyperperiod and the two triggers in Section VII-A. The first
  trigger uses energy already spent by jobs that missed their deadlines. The
  NOP trigger uses the full execution and energy requirements of the longest
  missed job. The lowest **positive** offer determines charging duration,
  rounded up to whole slots. The minimum observed offer, including zero,
  is used for the threshold update. Equal longest misses are tied by
  larger energy demand.

For comparison against PARTsim AB/AN, record the energy and dispatch model
for each method. The existing global AB/AN experiments allow all cores to
draw from one battery, use the same-slot protocol, and harvest during
computation. A comparison of these configurations measures the combined
effects of scheduling, task partitioning and battery management.
The [four-method suite](../hearts/README.md) uses the same tasksets,
released jobs and external energy inputs for both Celebi variants,
GLOBAL-AB and HEARTS.

## Checks

```sh
python -m unittest discover -s test -p test_celebi_comparison.py
```

The tests reproduce the one-core examples in Figs. 2, 4, and 5, check four-core
energy isolation and simultaneous execution, and compare the offline energy
ledger against direct slot-by-slot replay on randomized cases.
