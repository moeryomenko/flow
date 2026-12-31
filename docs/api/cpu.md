# Registered vector dispatch

Include `<flow/cpu.hpp>` and link `flow::cpu`
(`find_package(flow CONFIG REQUIRED COMPONENTS cpu)`). The target
uses the same hosted task/vector worker fabric as `flow::hosted`,
which also remains usable for this API. `schedule(vector_scheduler)`
still schedules arbitrary work.

For allocation-free synchronous operations, see
[masks, ordered folds and independent batches](cpu-primitives.md).

## Worker placement and registration

Construct a `fixed_thread_pool` with
`execution::fixed_pool_placement::pinned_vector` to enable registration.
This placement is built on Linux x86-64 with the GCC or Clang GNU
frontend. Setup uses the constructing thread's effective affinity mask and
Linux `thread_siblings_list` topology. It selects one allowed logical CPU
per distinct physical core and pins **all** pool workers, including the
task view. Setup throws `std::runtime_error` if it cannot establish that
placement, including when the kernel affinity mask does not fit
`CPU_SETSIZE`. The portable pool continues to support both scheduler views
but cannot register an ISA-specific kernel.

Setup probes CPUID and XCR0 on each pinned worker and intersects their
capabilities. AVX2 requires AVX and OS-managed XMM/YMM state; the FMA
variant additionally requires FMA. The wide variant requires AVX2, FMA
(enabled by the Clang target), AVX-512F, and OS-managed opmask and ZMM state.
Keep the certified workers'
affinity, cpusets, online CPUs, topology, and execution capabilities
stable until join. Quiesce and rebuild the pool before changing those
settings. Affinity neither reserves cores nor excludes external SMT
sibling activity. The pool does not enable any intra-pool SMT pairing.

`register_kernel(vector_scheduler, kernel_manifest)` validates the
built-in version 1 combinations below. It returns an immutable,
copyable `kernel_handle`, or `kernel_error::invalid_manifest` (invalid
combination) or `kernel_error::unsupported` (uncertified ISA). Registration
does not allocate or block. It may run concurrently on a live pool.
Handles borrow the registering pool and may be used concurrently.
There is no automatic scalar fallback; a caller may separately submit
its own alternative through the task view.

| `kernel_kind` | `vector_isa` | `numerical_mode` | Extra settings |
|---|---|---|---|
| `affine_f32` | `avx2`, `avx512f` | `split` | `temporal` or `streaming`; no probe settings |
| `affine_f32` | `avx2_fma` | `fused` | Same as above |
| `probe_u32` | `avx2` | `split` (integer kernel) | `temporal`; 1–64 hops, 1–8 rounds per segment, at most the hop count; optional `prefetch_next` |
| `probe_refill_u32` | `avx2` | `split` | Same bounds as the fixed probe, temporal stores and demand only |
| `positive_square_sum_i32` | `avx2` | `split` | Temporal stores, no probe settings |

Affine writes `input * scale + bias` using `dispatch_options` (default
identity parameters). Split rounds the multiply and the add separately;
fused uses one FMA rounding. Each variant fixes round-to-nearest-even,
masks floating-point exceptions, preserves subnormals, and restores the
worker's previous MXCSR before yielding or retiring. There is no
reassociation, approximation, or reduction. Reproducibility is scoped to
one selected variant, supported platform and compiler build; NaN payload
identity across builds or variants is not promised.

The fixed probe treats the input as a table of native `uint32_t` next indices, and
`starts` as one initial index for each output. It follows at most the
requested number of hops and writes the resulting index. A starting or
loaded index outside the table produces `UINT32_MAX` for that chain.
An operation interleaves up to eight chains and preserves their next
indices and leases across yields. It never waits for a prefetched address
to become cache-resident. `prefetch_next` requests L1-oriented read
prefetch (`T0`) for the next legal element of each live chain, at most once
per chain per round and never after the final hop.

The refill probe computes the same per-ID result. Each segment advances
one batch of eight slots for at most `r = probe_rounds_per_segment` rounds.
A round advances each active ID by at most one hop. A terminal lane writes
its result immediately and can take a new ID at the next round. Each ID
consumes at least one slot-round, even with an invalid start. The bound
per segment is `p = 8*r` starts, indirect demands and outputs each. The
conservative modeled charge is `{3*p+8,p,p,0}`, including write allocation.
There is no speculative issue. IDs, next indices and remaining hops are
local to the operation. Only the complete result is consumable on value.

The integer reduction sums the squares of the positive elements of a
native `int32_t` span modulo 2^64. A segment consumes up to 1,024 elements.
Two AVX2 accumulators feed one operation-local partial. The final segment
writes a single native `uint64_t`. Every segment, including the tail, uses
the common experiment envelope `{195,66,0,0}`. This covers input, possible
scratch read and write allocation for the staged control, output and slack.
Both integer kernels ignore the affine scale and bias.

## Bindings and completion

`dispatch(vector_scheduler, kernel_handle, kernel_bindings, dispatch_options)`
returns a lazy sender. It owns its lease values; `connect` copies them
into the immovable operation state and requires nonthrowing receiver
capture. Keep the pool alive through all uses of its schedulers, handles,
senders and operations. Keep memory identity records and backing alive
under the lease contract. Input must already be published by its producer
when the operation starts, including when it comes from a completed
receive slice. The leases protect lifetime and exact extent. Callers must
separately exclude concurrent writes to inputs and concurrent accesses to
outputs, including accesses through distinct mappings of the same memory.

- Use nonempty, 4-byte-aligned ranges whose sizes are multiples of 4.
  Supply native binary32 storage for affine and live native `uint32_t`
  elements for the probe table. No operation reads bytes outside the
  supplied ranges, even when a lease retains a larger parent allocation.
- Affine requires equal input/output byte lengths and an empty `starts`
  lease. Streaming also requires a 64-byte-aligned output and a
  whole number of 64-byte output cache lines. Choose it explicitly for
  write-only results when avoiding output-cache allocation is useful on
  the deployment; temporal is the default.
- Reduction requires an empty starts lease, a writable output of exactly
  eight bytes aligned for `uint64_t` and no overlap with input.
- Either probe requires `starts` and output of equal length and a table of no
  more than `INT32_MAX` elements. The output must be writable and may not
  overlap either input (for affine, it may not overlap the input).

`start` validates the bindings and makes one bounded, non-waiting
publication attempt. Failure completes inline with `dispatch_error`;
`busy` may be retried by connecting a new operation. Already-requested stop
or closure found during publication completes inline with stopped. Value
completion is delivered on the vector view's worker. With an
`inplace_stop_token`, the worker checks the token at commit. For other
stoppable token types, the worker polls outside scheduler locks after
claiming a ready segment and revalidates admission before committing.
The worker also checks stop after commit before running and before
freezing the terminal outcome. A stop seen before admission consumes no
segment charge. A committed charge is retained even if the body is
skipped. Polling does not wake the pool or interrupt a tile. Once the
outcome is frozen, delivery
does not poll again. A stopped operation may have written a prefix,
an arbitrary subset of IDs for refill, or even the final result if stop
raced the last store. Consume results only on value.
Operation leases and the queue entry are retired before invoking the
receiver. Receivers may run concurrently on different workers and may
destroy the completed operation.

Affine segments process at most 4,096 elements; tails write only the
remaining bytes. Each issuer of streaming stores executes a store fence
and compiler ordering before its segment settles, including between
tiles and before stop delivery. The fabric's mutex then publishes the
result; the receiver must synchronize separately with any other consumer.
The fence is not a storage-durability guarantee.

All kernels use reserved queue backing and fixed operation-state
scratch. The internal admission ledger charges modeled read/write lines,
irregular accesses and prefetch requests for each segment in observe
mode. A continuation settles its permit before yielding and reacquires
admission in the same bounded queue slot. There are no general heap
allocations or capacity waits in the library's `connect`, `start` or
tile body. Hosted pool setup allocates backing and starts threads; this
is not an installed STATIC managed provider. The feature manifest lists
built ISA variants independently of a pool's certified capabilities.

## Adaptive probe selection

Include `<flow/cpu/adaptive.hpp>`. This experiment is opt-in. The default
dispatch path does not collect timings. Register two demand-only AVX2
certificates on the same live vector scheduler. The same hop limit
(1–64) and segment length (1–8 rounds, at most the hop limit) apply to
both. Invalid settings and unsupported placement return a registration
error. There is no implicit ISA fallback.

For the hosted execution API, include `<flow/execution/hosted.hpp>`, link
`flow::execution_hosted` and call
`flow::execution::register_probe_pair(ves, 16, 4)` with a public vector
scheduler. This Flow extension returns the same expected pair or
`kernel_error` as the CPU function. Shape errors report `invalid_manifest`
before the capability check. A portable pool reports `unsupported` for a
valid shape. Registration is nonthrowing, allocates no storage, waits for
no queue capacity and submits no work. Both handles borrow the same pool.
Dispatch on a different pool reports `dispatch_error::wrong_pool`. Keep the
pool and the backing for all leases alive through completion. Concurrent
readers can select from the immutable pair. Serialize changes to any
separate feedback policy.

```cpp
auto pair = flow::cpu::register_probe_pair(scheduler, 16, 4);
if (pair) {
  constexpr flow::cpu::probe_policy config{};
  static_assert(config.valid());
  flow::cpu::probe_selector policy{64, 16, config};
  // Keep policy for this entire stream of comparable submissions.
  const auto mode = policy.current();
  const auto handle = pair->select(mode);
  // Bind handle once for a dispatch or runtime_vector_stage.
  // Keep it unchanged on retry and through all segments.
}
```

One owner serializes decisions and feedback. Keep at most one outstanding
operation per selector. After successful terminal completion and result
validation, pass elapsed nanoseconds to `policy.observe(wall_ns, ts_ns)`.
Both start at the same instant, before submission retries. Measure the
whole graph and the completion of a comparable, independent managed task
in it. Invalid times (zero or TS later than the graph) reset the selector
and return false. Call `reset()` on errors or stop. Reconstruct the
selector if shape, pool or budget changes. Without comparable feedback
use an explicit mode.

The third constructor argument is a copied `probe_policy`. Omitting it
preserves the original selector settings. Check `valid()` before use.
The selector stays fixed for invalid policies, fewer than 16 logical IDs
or a hop count outside 2–64. A reset preserves configuration. Construct
a new selector on policy changes. Do not share mutable feedback state.

| Field | Valid range | Default | Meaning |
|---|---|---|---|
| `entry_pct` | 1–40 | 8 | Required wall-time reduction for refill relative to fixed |
| `exit_pct` | 1–40 | 4 | Required reduction for fixed relative to refill |
| `min_wins` | 5–8 | 6 | Winning pairs required in either direction |
| `dwell` | 8–256 | 64 | Successful observations held after each window |
| `ts_guard_pct` | 0–5 | 5 | Maximum allowed TS peak increase in refill relative to fixed |

`current()` returns the next mode. `incumbent()` reports the last winner,
initially fixed. During `sampling()`, eight pairs alternate their order.
Each vote needs the configured percentage improvement, including equality.
A refill TS maximum **above** the allowed increase forces fixed regardless
of votes. Otherwise keep the incumbent if neither mode wins. Only integer
comparisons are used. `probe_selector::pairs` is the fixed pair count,
and `probe_selector::dwell` names the default hold length. The active
hold length is the value copied from the supplied policy.

These settings do not guarantee any latency percentile. The private
[calibration fixture](../../benchmarks/probe-budget/README.md) explores
the product of policies and budgets, then verifies one frozen choice.
No tuning code, CPU model table or generated profile is installed.

Only successful results coincide by logical ID. Stop may expose different
partial output subsets. Consume output on success only. Admission still
uses the selected certificate's own static segment charge. The selector
does not edit credits, access the clock, allocate, wait or submit work.
Choose a [shared CPU profile](runtime.md#fixed-cpu-admission) offline and
construct a new runtime to change it.

## Vector pool qualification

`flow::cpu::qualify_vector_pool(workers, isa)` in `<flow/cpu.hpp>` returns
a `vector_qualification` snapshot by value. Call it during setup when a
consumer needs a reason before constructing a pinned pool. It may read
sysfs, allocate, start and join a probe thread, and propagate allocation
or thread creation exceptions. Concurrent calls use independent storage
and leave the caller's affinity unchanged. The result owns no resources.

`allowed` counts CPUs in the effective mask. `cores` counts selected
physical cores up to the requested worker count. `verified` counts the
selected CPUs that passed pinning, mask readback and ISA checks.
The `status` field has type `vector_status`.

| Status | Meaning |
| --- | --- |
| `ready` | Every selected worker passed the requested ISA and OS state checks |
| `backend_unavailable` | This build lacks the native Linux x86-64 backend |
| `affinity_unavailable` | The effective CPU mask was empty or unreadable |
| `topology_unavailable` | Sibling lists could not be opened |
| `invalid_topology` | Empty, malformed or inconsistent sibling lists always fail qualification, even in auto mode |
| `insufficient_cores` | Too few distinct physical cores in the mask |
| `bind_failed`, `mask_mismatch` | Pinning failed or readback was not the selected CPU alone |
| `unsupported_isa` | The requested CPU features or register state were absent |
| `invalid_request` | Zero workers or an unknown ISA |

The snapshot grants no certificate. The pool verifies the actual workers
again. A failure after a ready result fails the hardware test. On a
qualified host run the following from the source root with verified
Boost.UT headers and the exact installed liburing version.

```sh
FLOW_UT_INCLUDE="$PWD/build/format-ut/include" \
FLOW_LIBURING_VERSION="$(pkg-config --modversion liburing)" \
FAMILY=gcc STANDARD=23 SANITIZER=none FLOW_VES_POLICY=required \
bash .github/ci/execution-routing.sh
```

The default `auto` policy permits CTest exit 77 only for the two named
hardware processes with a matching unavailability reason. Portable
registration, invalid shapes and environment checks always run. The
workflow tests portable C++23 and portable C++26 separately with GCC
and Clang and with none, address, undefined or thread instrumentation.
A portable C++26 run does not qualify the strict profile.
