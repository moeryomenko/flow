# Joint probe selection and CPU admission experiment

This is a standalone C++23 consumer of an installed Flow runtime plus an
offline Python 3.11+ experiment. Neither the fixture nor the generated
settings are installed by Flow. The public selector is independent of CPU
model and uses the caller's feedback. The benchmark targets Linux x86-64
on a Ryzen 7 7800X3D with io_uring and five distinct allowed cores.

## Run

Start in the root of a P0–P2 checkout with Flow installed at `prefix`.
Choose allowed CPUs from the actual topology. The example IDs denote the
two workers, I/O owner, retirement worker and producer, in that order.
Keep SMT siblings free. Run timing and profiling separately.

```bash
set -euo pipefail
src=benchmarks/probe-budget
dir="$PWD/build/probe"
cmake -S "$src" -B "$dir" -G Ninja -DFLOW_PREFIX="$PWD/prefix" -DCMAKE_BUILD_TYPE=Release
cmake --build "$dir"
python3 -B -m unittest discover -s "$src" -v
python3 -B "$src/calibrate.py" --plan
lscpu -e=CPU,SOCKET,CORE,ONLINE
cpus=(0 1 2 3 4)
python3 -B "$src/calibrate.py" --check --cpus "${cpus[@]}"
args=(--exe "$dir/flow-p2-probe" --cpus "${cpus[@]}")
python3 -B "$src/calibrate.py" "${args[@]}" --smoke --seed 70 --out "$dir/pilot"
python3 -B "$src/calibrate.py" "${args[@]}" --seed 7800 --blocks 8 --samples 2048 \
  --screen-blocks 2 --keep 2 --max-switches 12 --min-speed 0.98 --max-tail 1.05 \
  --out "$dir/joint"
```

Output directories must be new. Use `--plan --exhaustive` to preview a
full search, then `--exhaustive` on a new series to measure every pair
without screening. A plan needs no target hardware. It makes no prediction.
The runner pins child processes and checks topology, binary and results.
No CPU policy settings are modified. A process creates a single fixed
admission ledger shared by two independently eligible TS and VES nodes.

The native executable takes positional arguments in this order.

```text
A B IO RET PRODUCER SAMPLES SEED PHASE MODE READ WRITE IRREGULAR PREFETCH BURST_SCALE ENTRY_PCT EXIT_PCT MIN_WINS DWELL TS_GUARD_PCT
```

Pin the process to exactly these five CPUs. The multiplier applies to
`{514,257,64,64}`. Mode is `fixed`, `refill` or `adaptive`. Both certificates
are demand-only AVX2. A selector belongs to one sequential stream of
comparable operations. It freezes the handle before retrying submission
and observes validated success only. All 64 logical IDs are checked.
The controller's 32 warmup choices and times are recorded on stderr.
CSV rows exclude warmup. TS ends inside its callback, the VES marker
includes scheduling on the I/O owner, and wall time ends at graph
completion. The producer cycle includes selection, validation and
feedback. Rate is the count of graph pairs divided by summed cycle time.
There is one outstanding graph. Overlap of the two bodies is not guaranteed.

## Selection procedure

- `grid.json` crosses each budget with every policy. The first entry
  in each axis preserves the default. `b0-p0` is the baseline. Read rates,
  write work, irregular accesses and prefetch are modeled units. Prefetch
  rate remains constant since these probes make no prefetch requests.
- Each point runs on actual dense, sparse and alternating phased graphs.
  Short screening keeps two non-default policies per budget and always
  retains its default policy. All budgets remain eligible. The exhaustive
  mode evaluates all points at full length. Stage seeds are disjoint.
- Train on new blocks. Gate per phase on median paired throughput, TS,
  VES and graph p99, plus changes of incumbent per 1000 graphs. Compare
  against baseline, both fixed controls and both crossed adaptive
  controls. Within feasible pairs minimize the maximum reference-normalized
  active rate and then burst. Among pairs within 1% of the best worst-phase
  speed for this cost, prefer lower churn and then lower worst tail.
- Freeze a single pair. Confirm with new seeds and independent permutations
  including an unseen `shifted` workload. This uses a rotated period of 512
  with dense and sparse runs of lengths 37, 149, 83 and 243. Use pointwise
  95% order-statistic intervals for the block median. Bound throughput
  from below and each tail and churn metric from above. Forced refill
  comparisons are diagnostic. Count a switch only after observing the
  first hold. In at least half the mixed blocks per workload, require
  votes in both directions from distinct homogeneous phases. A TS guard
  exit cannot qualify as an exit by votes. No holdout reselection.

Inspect `report.md`, `selection.json`, `validation.json` and raw traces.
Only exit 0 with `status.json` set to `VALIDATED` qualifies the local
`validated/profile.hpp` and `profile.json`. Supply `calibrated_flow::profile`
to both fixed CPU runtime functions and `calibrated_flow::policy` to the
selector constructor. Recreate the runtime to change budgets. Keep prior
settings on smoke-only, unsupported (77), inconclusive (3), interrupted or
failed runs. All grid values, gates and the one-percent tie rule are
experimental assumptions. Repeat on other working sets and offered
loads before recommending a policy.
