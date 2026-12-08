# Paired comparisons for global AB, HEARTS and Celebi

This experiment uses PARTsim's taskset generator, workload-to-energy
model, synthetic harvesting source and LOAD-CROSS energy normalization.
All compared strategies use exact energy arithmetic in Python. The
native conformance test checks GLOBAL-AB and GLOBAL-AN against the
same-slot C++ simulator.

Reference: HEARTS, DOI [10.1007/s11227-024-06685-7](https://doi.org/10.1007/s11227-024-06685-7),
in particular Section 3.5 (low-utilization groups) and Algorithms 5–7
(PALAP, PASAP, and rolling windows).

## Experiment suites

| Suite | Core count | Task count | Methods | Question |
|---|---:|---:|---|---|
| `baselines` | 4 | 10 | GLOBAL-AB, HEARTS, CELEBI-OFFLINE, CELEBI-ONLINE | How do the four scheduling and energy-management configurations perform on the same external inputs? |
| `hearts` | 4 | 10 | HEARTS, GLOBAL-AB, GLOBAL-AN | How does forecast-based window planning on fixed partitions compare with online global energy-aware RM? |
| `partitioned` | 4 | 10 | PARTITIONED-AB, GLOBAL-AB | With identical ASAP-BLOCK energy rules, how does fixed CPU assignment compare with a shared CPU pool? |

The method labeled HEARTS adapts the paper's energy planner to sequential
tasks grouped on fixed cores. Multiple tasks can share a core. Results
apply to implicit-deadline sequential tasks and the specified shared-energy
model. In the `partitioned` suite, both AB methods use the same online energy
rule with different CPU placement policies.

## Common contract

- Identical paired taskset, energy trace, battery capacity, initial charge,
  release interval and observation horizon within each cell. All tasks are
  synchronous, sequential periodic tasks with implicit deadlines (`D=T`).
  RM methods follow the canonical taskset ordering, breaking equal-period
  ties by the frozen task priority order.
- Four homogeneous cores and zero initial charge. Costs are fixed per
  execution slot. Static, migration and separately modeled scheduler
  energy are zero in all methods.
- For shared storage, with battery `b[s]` before collection, offered
  energy `h[s]` and selected
  execution cost `p[s]`, require `p[s] <= b[s]+h[s]`; then
  `b[s+1] = min(capacity, b[s]+h[s]-p[s])`. Spill is the surplus above
  capacity after current-slot expenditure.
- Both Celebi variants receive one quarter of the offered energy and
  capacity per core. Each core either executes a job using its own
  pre-slot battery or collects its energy share. In `baselines`, all
  four methods see identical total offered energy and total capacity.
  The measured differences include each method's placement, storage and
  collection rules. See the [Celebi model](../celebi/README.md).
- Energy arithmetic is rational: use the existing exact raw trace and its
  exact material scaling; convert every energy value to a common integer
  unit without rounding. This isolates the algorithms from binary64
  threshold artifacts. The scaled reference trace does not claim bitwise
  identity with arbitrary native floating-point configurations.
- To evaluate all methods over the same complete jobs, releases occur at
  `r < horizon - max(T)`. All generated jobs have deadlines strictly before
  `horizon`; the full horizon including the idle tail is replayed. This
  finite-release contract prevents censored trailing jobs from biasing the
  pass rate. The `baselines` suite passes this cutoff to both Celebi
  variants and checks each generated job's task, release and deadline.
  Online methods discard a missed job at its deadline.
- HEARTS receives the actual offered energy as a perfect forecast **within
  each planning window**. Online AB/AN use the energy available in the
  current unit of time. Celebi-Offline sees the entire offered trace.
  Celebi-Online uses the current offer and its pre-slot battery at runtime.
- Canonical period range 40–200 ticks, one tick = 1 ms on the configured
  PARTsim model. The sampled per-task utilization is 0.01–0.8 before
  integer WCET conversion. The generator checks the resulting total
  utilization against its target with tolerance 0.01. Actual values are
  saved with the tasksets. The bounded-simplex UUniFast sampler translates
  or reflects the utilization simplex to sample from its nearer endpoint,
  preserving its uniform conditional distribution while avoiding rare
  acceptance at high aggregate utilization. This option has distinct
  generation identities; the legacy generator and existing experiment
  defaults remain unchanged. Formal cases use 120 tasksets/cell and 60000 ticks.

## Scheduling rules

**HEARTS** uses the same deterministic partition search as both Celebi
variants. It considers tasks in descending utilization order and tries the
least-loaded cores first. Each core's total utilization must be at most one.
If no assignment exists, report `NO_CPU_PARTITION`. The window planner checks
job deadlines for the chosen assignment.

The window width is the largest period. Process tasks in priority order
and their complete jobs in release order. To place a unit of execution,
require a free slot on the task's assigned core and enough shared energy.
Previously reserved execution also occupies its assigned core. Try placing
every unit as late as possible (PALAP). If any placement fails, discard
the tentative plan and try again from the original reservation state as
early as possible (PASAP). Advance the executing prefix to the earliest
next unplanned release, carry forward reserved execution into the
overlapping next window, and extend the window by its width. If both
attempts fail, report `NO_WINDOW_PLAN`.

The exact shared-energy ledger uses a constant per-unit execution cost
for each task. Given already-planned expenditure `used[s]`, the minimal
pre-collection battery needed to honor the suffix is

```
needed[end] = 0
needed[s] = max(0, needed[s+1] + used[s] - h[s])
```

All requirements must fit capacity. Inserting a new cost at slot `s` is
allowed exactly when
`b[s] + h[s] - used[s] - cost >= needed[s+1]`.
This preserves energy for already placed work, including execution
retained from previous windows. The ledger updates both the forward
battery and the backward requirement after every successful insertion.
Exhaustive independent forward feasibility checks cover small
finite-battery inputs. A planning failure describes the two placement
attempts on the chosen fixed assignment.

**GLOBAL-AB:** visit ready jobs in RM order, assign at most four, stop at
the first insufficient-energy job. **GLOBAL-AN:** skip unaffordable jobs and
continue looking for affordable ready jobs. Both allow movement across cores.

**PARTITIONED-AB:** search for any CPU-feasible fixed assignment with
uniprocessor RM response-time analysis (complete backtracking with
symmetry elimination and CPU-load pruning). Pick the first deterministic
CPU-feasible assignment in decreasing-current-core-load order. The
partitioner uses no future energy information; it is not energy-optimal.
No assignment produces `NO_CPU_PARTITION` and remains in the denominator.
At runtime select one highest-priority ready task per assigned core, order
those heads by the common RM order and apply the same ASAP-BLOCK energy
prefix. A cheaper lower-priority local job cannot bypass its local head.

## Run

From the repository root in its normal Python environment:

```bash
# Four methods on two common tasksets, 1000 ticks per method.
python scripts/run_hearts_comparison.py --suite baselines --campaign smoke --output runs/baselines-smoke

# HEARTS and AB placement suites, two tasksets each, 1000 ticks.
python scripts/run_hearts_comparison.py --campaign smoke --output runs/hearts-smoke

# Full ten-task HEARTS comparison grid.
python scripts/run_hearts_comparison.py --suite hearts --campaign all \
    --prepare-workers 4 --workers 4 --output runs/hearts-formal

# Full ten-task AB placement comparison grid.
python scripts/run_hearts_comparison.py --suite partitioned --campaign all \
    --prepare-workers 4 --workers 4 --output runs/partition-ab-formal
```

The three campaigns may be run separately using `--campaign uc|ue|capacity`.
`--samples-per-cell`, `--horizon` and `--seed` allow explicitly labeled
smaller studies. Each formal suite has 57 cells:

- UC: 0.1–0.9 per core, 3 fixed absolute supply levels (existing low, medium,
  high LOAD-CROSS sources), battery multiplier kappa=10. Record actual UE.
- UE: 0.1–0.9 using service-only normalization at UC=0.3, 0.5, 0.7,
  kappa=10. The workload is held fixed and only the supply scale changes.
- Capacity: kappa=1, 5, 10 at UC=0.5 and UE=0.6. Capacity is kappa times the
  sum of the largest four task per-tick demands, as in LOAD-CROSS. Initial
  charge stays zero so a capacity increase does not add starting energy.

The raw harvesting trace is normalized over 60000 ticks even in smoke mode,
so a shortened smoke run does not change the input scaling. The tasksets
are reused across supply and capacity conditions at the same UC. Output
directories must be new; a failed or partial run is never silently replaced or
treated as completed.

With `--suite baselines`, use `--celebi-threshold` to set the initial
per-core threshold of Celebi-Online in joules. The default is the
standalone replay value of 1. The selected value is recorded in
`config.json`. The `both` selection runs the `hearts` and `partitioned`
suites.

## Read results

The ten-task comparison uses the model identifier
`hearts-comparison-same-slot-exact-v2`. Earlier results describe the
four-task, dedicated-core experiment and have their own source version.
The four-method suite has its own identifier
`ab-hearts-celebi-paired-exact-v1`.

- `config.json`: grid, model, counts, seed, source-code hashes, observation
  contract.
- `material/` and `tasksets.jsonl`: auditable canonical taskset and service
  projections, priority/workload hashes and target/actual UC.
- `results.jsonl`: per-method rows with taskset hash, raw trace identity,
  scale, battery capacity, initial energy, actual UE, finite release cutoff,
  results and execution/energy metrics. Explicit planner window counts,
  placement mapping, or partition failure are included where relevant.
  The four-method suite also records `jobset_hash`, `energy_model` and
  `foregone_j` for the offered energy missed during computation.
- `summary.csv`: WholePass (all eligible jobs complete by deadline) rate,
  planning/partition failures, observed miss rate, weighted mean response
  time of completed jobs, spill ratio and median reference scheduling time.
- `paired_comparison.csv`: both pass, both fail, only method A/B passes,
  and paired pass-rate difference for each cell/method pair.
- `COMPLETE.json`: written only after all requested pairs and summaries
  finish. Use only completed runs for figures.

A `NO_WINDOW_PLAN` or `NO_CPU_PARTITION` is an unsuccessful taskset for
WholePass, but not an invented deadline miss or execution trajectory.
Trajectory metrics for those cases are null; summary miss/response/spill
rates use only complete trajectories and report their denominators.
Those conditional metrics should not be used alone to claim superiority
across methods with different failure counts. WholePass is the primary
metric; use the paired comparison table rather than comparing unpaired
tasksets. Reference-Python scheduling time includes planner/partition work
and excludes the independent validation pass. Celebi timing fields are
empty because its replay currently measures feasibility and metrics in
the same loop. Use `--workers 1` for less-confounded timing comparisons
of the instrumented methods.

## Schedulability-test acceptance ratio

[Bini and Buttazzo (2004), Section 6](https://doi.org/10.1109/TC.2004.103)
divide the number of task sets accepted by the test under evaluation by
the number accepted by an exact schedulability test for the same problem.
The four-profile archives provide finite-run WholePass outcomes. Computing
acceptance for those inputs requires the test and exact verdicts for the
chosen scheduling, release and energy model.

Run the acceptance summary once both decision files are available.

```sh
python scripts/analyze_schedulability_acceptance.py \
  --test-results test_verdicts.jsonl --exact-results exact_verdicts.jsonl \
  --output acceptance_rates.csv
```

Each JSON line contains `model` (the supply profile), `uc`, `ue`, `method`
and `case_id` as strings. Use the same identifiers in both files. A
`case_id` identifies one sampled case in one load cell, including its
target scheduling policy, tasks, priority rules, admissible releases,
supply, storage, and observation interval if applicable. Tests of the same
case use the same `case_id` and exact verdict. Use `method` to label the test.
The test file also contains `test_accepted`, and the exact file contains
`exact_schedulable`, both as JSON booleans. Include a row for each planned
case in both files and retain the exact checker's version and model with
those results.

The CSV reports both counts and the ratio per load cell, per computation
load, and per profile and method. If the exact test accepts zero cases in
a group, its ratio cell is empty. Each group totals the paired counts
before division. The analyzer rejects missing or unresolved verdicts,
duplicate cases, conflicting load cells or exact verdicts for the same
case, and a test acceptance contradicted by the exact check.

## Verify

```bash
python -m unittest discover -s test -p test_hearts_comparison.py -v
# To include native C++ conformance after building the same-slot branch:
PARTSIM_TEST_BINARY=/absolute/path/to/build/rtsim/rtsim \
    python -m unittest discover -s test -p test_hearts_comparison.py -v
PARTSIM_TEST_BINARY=/absolute/path/to/build/rtsim/rtsim \
    python -m unittest discover -s test -p test_same_slot_energy.py -v
```

The native test compares **every selected job per tick**, completion/miss
counts and all energy-ledger totals for GLOBAL-AB and GLOBAL-AN with
high/low variable harvest including exact threshold, spill, blocking,
nonblocking bypass and deadlines. New-method tests verify rollback on
PALAP failure, shared-core occupancy in overlapping windows,
finite-capacity reservation insertion, partition completeness on small
cases, independent trajectory replay, release cutoff, conservation and
paired-input consistency.
