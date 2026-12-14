# Scheduler lifecycle microbenchmarks

Build `sched-flow-lifecycle` with the installed-package CPU workload
project. The microbenchmark exercises the same deterministic work across
execution and composition paths.

| Path | Timed operations |
|---|---|
| `direct` | Batched useful work, iteration, and checksum folding |
| `inline` | Sender composition, connect, start, useful work, and receiver delivery |
| `caller` | Connect and submit to the manual execution context, caller-driven dispatch, useful work, and receiver delivery |
| `cross-thread` | Connect and submit to the run loop, worker dispatch, useful work, and blocking completion delivery |
| `dependency-chain` | Two dependent sender continuations dividing the iteration count |
| `fan-in` | Join a partial result and a remaining-iterations sender before completing the work |
| `bulk` | Two serial indices of the default inline bulk sender, each executing part of the recurrence |
| `cancel-queued` | Submit a caller-driven schedule operation, request stop before dispatch, and verify stopped completion with zero useful iterations |
| `managed-ts` | Runtime-owned task scheduler publication, scalar continuation, and blocking receiver completion |
| `managed-ves` | Runtime-owned vector scheduler publication and the same scalar continuation, with blocking receiver completion |
| `flow-ts` | Submit a runtime-owned graph with one scalar task and wait for its raw callback |
| `flow-ts-sender` | Connect and start the same scalar graph as a sender and wait for its report receiver |
| `flow-ves` | Submit a runtime-owned graph with one registered affine node and wait for its raw callback |
| `flow-ves-sender` | Connect and start the same affine graph as a sender and wait for its report receiver |

Calibrate on the executing host before freezing the measurement inputs.
Each line gives an iteration count and the observed process CPU time for
its calibration batch. Use separate processes for evaluation and keep each
calibrated iteration count fixed across matched paths. Calibration results
do not enter evaluation.

```sh
bin=/path/to/sched-flow-lifecycle
for target in 0 100 1000 10000 100000 1000000; do
  "$bin" calibrate "$target"
done

# Supply an iteration count from the corresponding calibration row.
for path in direct inline caller cross-thread dependency-chain fan-in bulk; do
  "$bin" "$path" 10000 "$iterations"
done
"$bin" cancel-queued 10000 0
for path in managed-ts managed-ves; do
  "$bin" "$path" 10000 "$iterations"
done
SCHED_FLOW_LIFECYCLE_BINARY="$bin" python3 -B -m unittest discover \
  -s benchmarks -p test_lifecycle.py
```

Wall and process CPU data are measured across the batch and reported in
nanoseconds. Process CPU time includes the submitting thread and worker,
where present. Divide by verified completion count for per-operation costs.
Use a matched direct batch as a proxy for useful CPU cost when estimating
scheduling efficiency. That estimate includes batch bookkeeping and can
exceed one within measurement noise. A single batch is one observation.
Tiny tasks are measured without per-operation timers, so these rows carry
no latency percentiles. Process-wide counters collected around the external
command also include setup, serialization and the untimed checksum
reference. Keep these scopes separate when comparing measurements.

The managed paths require local runtime support and exit 77 when the
provider is unavailable. They run the same scalar useful work on their
respective scheduler lanes. A transient busy result is counted and retried
within a bounded interval. Timing includes busy retry cost, and only
successful checksum-verified completions count as useful work. Use native
replay traces to inspect registered vector-kernel execution.

## Managed flow batch boundaries

The graph paths all use depth-one notification pacing. Each pair uses the same
graph and work through `runtime::try_submit` or `runtime::submit_flow`.
For both VES graph paths, `ITERATIONS` is the affine element count. The
raw callback borrows result spans. The sender receiver inspects an owning
report by reference. The comparison measures these two API contracts,
including report construction and admission retries affected by slot reuse.
Retained user report and lease copies can outlive either batch interval.

| Scope | Fields in the version 2 receipt | End of interval |
|---|---|---|
| Caller-visible batch | `wall_ns`, `process_cpu_ns` | The last notification has been observed, the caller has consumed the result and accumulated the checksum, and the sender operation state has been destroyed. This preserves the historic caller-visible timing scope. |
| Complete runtime batch | `complete_wall_ns`, `complete_process_cpu_ns` | Same start. One final fence confirms all accepted runtime tails after the caller batch. The interval includes the tail counter and the cost of waiting for and observing its final count. There is no tail wait between operations. |
| Shutdown | `shutdown_ns` | Separate interval from the shutdown request through join. |

The receipt checks `accepted == delivered == confirmed_runtime_tails == count`
and `offered == count + busy_retries + full_retries`. `delivered` counts the
historical `receiver_delivered` handoff, which still supplies delivery and
downstream histograms and deadline/prefetch attribution. The raw slot stays
occupied through callback return. The sender frees its slot before delivery
and holds a detached scope obligation through the remaining work.

### Managed completion diagnostics

Use `--trace --seed N` for up to 1024 accepted flows. The receipt identifies
itself as diagnostic and records the following steady-clock checkpoints in
nanoseconds. Each pair of caller and runtime records is matched using runtime
generation and offer ID, with the original flow handle checked inside the
benchmark. Runtime records exist only for accepted flows.

| Event | Sample point |
|---|---|
| `offer_begin`, `api_return` | Before the accepted attempt's sender factory and connection or callback admission, with inputs prepared. `api_return` follows return of `start` or `try_submit`. |
| `handoff` | The existing internal `receiver_delivered` checkpoint. |
| `report_capture_begin`, `report_capture_end` | Surround the full owning report constructor, including storage initialization. Both are `null` for callbacks. |
| `slot_released` | Sampled immediately after the slot's release publication. |
| `delivery_enter`, `delivery_return` | Surround the runtime delivery call, including sender classification and the terminal chain. |
| `consumer_enter`, `result_published` | User benchmark callback or receiver entry, then the result publication checkpoint immediately before signalling the semaphore. |
| `caller_done` | After observing notification, consuming the result, accumulating checksum and destroying the sender operation state. Diagnostic trace draining and the final fence follow this point. |
| `runtime_tail_complete` | After delivery returns, the slot is released, lane bookkeeping is settled and the runtime-local report and detached association are destroyed. |
| `fence_observed` | After the shared batch fence returns to the caller. |

The sender order is handoff, capture, slot release, delivery entry, consumer
entry, publication, delivery return, runtime tail. The raw callback has no
capture phase and releases its slot between delivery return and runtime tail.
Equal timestamps are possible. API return and caller observation can occur
at different points in these sequences.

The diagnostic summary computes report capture and delivery call durations
per flow, along with `completion_tail_ns = runtime_tail_complete - handoff`
and `full_endpoint_ns = max(runtime_tail_complete, caller_done) - offer_begin`.
It also reports the delay from the latest caller or runtime endpoint in the
batch to fence observation. These are elapsed times. Use matched per-flow
intervals when deriving a phase duration. Percentiles of separate samples
cannot be subtracted to recover a phase percentile.

`flow_trace_ns` preserves the old CPU execution-end to node-terminal and
first attempt to handoff pairs when their trace is intact. Legacy CPU ring
loss makes those pairs unavailable. The separate completion ledger can
still be verified using the I/O handoff identity and its own records.
Missing, ambiguous or lost completion endpoints invalidate the diagnostic
receipt. The tool also reports process CPU during a 250 ms idle interval.
Use ordinary measurements for throughput and process CPU comparisons.

## Managed TS and VES diagnostic traces

The existing CPU replay runs managed TS and VES offers. Analyze a mixed
ledger and its matching replay receipt with the diagnostic adapter.

```sh
python3 -B benchmarks/cpu-workloads/lifecycle_trace.py ledger.json capture.json
```

The adapter checks the ledger digest and reruns the native trace validator.
It reports per-class flow intervals and individual segment intervals.
Retirement is represented by the runtime's memory-release timestamp.
Queue insertion and removal are unavailable because the current trace
does not identify them separately. Missing endpoints remain explicit.
The output includes the original capture quality verdict and both input
digests. Stage distributions describe only the captured diagnostic run.

## Registered affine kernel ladder

Use `calibrate-affine TARGET_NS` for the nonempty 100 ns through 1 ms
targets. It brackets candidate buffer lengths on the direct affine path,
records the actual measured CPU time, and reports the chosen element
count in `iterations`. Use that frozen count for each matched arm.

```sh
"$bin" calibrate-affine 10000
for path in affine-direct affine-ts affine-ves; do
  "$bin" "$path" 32 "$elements"
done
```

All three arms repeatedly perform the same binary32 `x + 1` transform
using alternating buffers. The TS path schedules the reference transform
on the managed task scheduler. The VES path dispatches the registered
AVX2 affine kernel with the same leased ranges and validates the whole
output, including a partial SIMD tail. Reported costs include dispatch
or scheduling and any observed busy retries. Calibration records describe
direct-path useful work and are kept separate from evaluation. The empty
task uses the scalar recurrence ladder with zero iterations.

## Paired lifecycle execution

The paired runner calibrates the direct reference, freezes the selected
iteration count and six execution orders, and qualifies all three paths
with a seed reserved for qualification. Each evaluation slot uses a
fresh seed and fresh processes. Every block contains one TS or other
fixed arm, one candidate, and a direct reference. Use a repetition count
that is a multiple of six, from 6 to 30. The runner pins each process to
one permitted logical CPU and checks its reported CPU at both endpoints.
Set the optional design field `cpu` to choose that CPU. It defaults to
the lowest permitted logical CPU. Managed workers and submitters share it.

For a scalar graph comparison, use `scalar-recurrence` with `flow-ts`
and `flow-ts-sender`. For an affine graph comparison, use `affine-f32`
with `flow-ves` and `flow-ves-sender`.

```json
{
  "schema_version": 2,
  "completion_contract_version": 2,
  "batch_boundary": "runtime-tail-confirmed",
  "pacing": "depth-one-notification",
  "binary_sha256": "<lifecycle binary digest>",
  "workload": "affine-f32",
  "fixed": "flow-ves",
  "candidate": "flow-ves-sender",
  "count": 128,
  "target_ns": 100000,
  "repetitions": 12,
  "qualification_seed": 71
}
```

```sh
python3 -B benchmarks/cpu-workloads/lifecycle_pair.py design.json "$bin" \
  --design-sha256 "$design_sha256" --mode measurement --out /path/to/evidence
```

The exact paired scorer uses the selected batch boundary for each matched
arm. It uses `caller-done` and `sequential-caller` for non-graph arms and
the direct reference. The frozen design records each arm's ownership,
pacing, selected boundary and instrumentation by mode. The direct batch
supplies the useful CPU proxy for each arm's scheduling efficiency. The
receipt preserves any undefined proxy due to timer resolution and retains
raw checksums, timing, retries and confirmed tails.

Use the same pinned design with a separate output directory for diagnostics.
The runner repeats the verified qualification workload with the seeded
managed trace. Hardware counters and event recording are optional. The
runner retains raw artifacts and SHA-256 digests. Statistical evaluation
stays `NOT_RUN`.
Pass the measured run's `frozen.json` and digest to profile exactly the
same calibrated work count and placement.

```sh
python3 -B benchmarks/cpu-workloads/lifecycle_pair.py design.json "$bin" \
  --design-sha256 "$design_sha256" --mode diagnostic \
  --frozen "$frozen" --frozen-sha256 "$frozen_sha256" \
  --out /path/to/endpoint-evidence
python3 -B benchmarks/cpu-workloads/lifecycle_pair.py design.json "$bin" \
  --design-sha256 "$design_sha256" --mode diagnostic \
  --profiler "$counter_bin" --profiler-sha256 "$counter_sha256" \
  --out /path/to/counter-evidence
python3 -B benchmarks/cpu-workloads/lifecycle_pair.py design.json "$bin" \
  --design-sha256 "$design_sha256" --mode diagnostic \
  --frozen "$frozen" --frozen-sha256 "$frozen_sha256" \
  --record-event cycles:u --out /path/to/sample-evidence
```

Counters cover the command and inherited threads, including setup,
verification and teardown. The affine workload reports counters per
verified completion with that full-process scope. The scalar workload
also executes an untimed recurrence oracle and leaves normalization
unavailable. The cycle samples include setup and verification too.
