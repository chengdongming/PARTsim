# Partitioned Celebi-Offline and Celebi-Online

This replay extends Islam and Nirjon, [RTAS 2020](https://doi.org/10.1109/RTAS48715.2020.00-14),
Sections VI–VII, by running independent copies of each single-core scheduler.
Both variants receive the same CPU-only, static partition. Tasks are
sequential, periodic, synchronous, and use implicit deadlines (`D = T`).
Each core schedules at most one released job per slot. Jobs can be preempted
on slot boundaries and can never migrate.

On a platform with `m` cores, each core receives `1/m` of the total initial
energy, optional total battery capacity, and offered energy in every slot.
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
deadline results, and per-core energy accounting. `captured_energy` is
gross harvest in harvesting slots and includes `spilled_energy`.
`foregone_energy` is the offered share forgone in computing slots.
`--trace` also records each slot's action, battery and threshold.
`NO_CPU_PARTITION` means that no static partition satisfies the energy-free
EDF utilization limit; neither Celebi method is run for that workload.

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
  positive-supply slots from latest to earliest. If those replacements
  alone cannot fit the whole job, it retries with the remaining empty
  zero-supply slots followed by the same replacement candidates. A trial
  must leave all later committed debits feasible and is rolled back if the
  full job does not fit. The approximate schedulability conditions in the
  paper are implemented as direct time and energy checks on the reservations.
- Online uses a CPU-only ALAP reservation table computed by EDF in reversed
  time. This gives jobs with later releases first choice of slots within
  their windows. A due reservation takes precedence when its slot is
  affordable. If it cannot be paid, the
  job's reservations are released and the core checks affordable
  unscheduled jobs in EDF order against free time up to their deadlines.
  On an unreserved slot at or below the supply threshold, an affordable
  reserved job can start ahead of its next reserved slot. The earliest
  such reservation is used, and that reservation is consumed. If none can
  run, the core rechecks the unscheduled list on that low-supply slot.
  Otherwise the core harvests, or does NOP when the share is zero. Remaining work drops at
  its deadline. The online decision receives only the current supply and
  battery state, while ALAP uses the known periodic task parameters.
- EDF orders by deadline, then release time, then input task order. The
  offline backward pass reverses that order. ALAP orders by release, then
  deadline, then input task order, all descending. Threshold updates use each
  core's own hyperperiod and the paper's two triggers. The lowest
  **positive** offer determines charging duration in the NOP trigger,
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
