# Changelog

## Unreleased

- Add [conditional sender composition](docs/api/execution-v2.md#conditional-composition-flow-extension)
  with `flow::execution::if_then_else`, lazy branch selection and
  signature-specific scheduler queries for C++23 and C++26.
  The predicate now observes live input values before capture, even when
  the first move throws. Branches reuse predecessor storage. Nonthrowing
  setup no longer adds an exception signature in a concrete environment.
  Rebuild consumers that depend on the operation layout or signatures.

- Add [environment-based vector dispatch](docs/api/execution-v2.md#dispatch-through-the-receiver-environment)
  and [vector pool qualification](docs/api/cpu.md#vector-pool-qualification).
- Hide stale scheduler routes after domain rewrites. Final domain owners
  can opt into inherited routing with `enable_passive_domain`. Rebuild
  affected sender expressions and their static operation storage.
- Diagnose undeclared child completions in mapping, selection and
  continuation handlers with `FLOW_UNDECLARED_COMPLETION`.

- Add [value projection](docs/api/execution-v2.md#value-projection-flow-extension)
  with `flow::execution::select<I...>` and expose
  [paired probe registration](docs/api/cpu.md#adaptive-probe-selection)
  through `flow::execution::register_probe_pair`. Both are Flow extensions.
- Preserve proven completion routes across `finally`, `finally_always`
  and `with_resource`. Ambiguous routes no longer give nested work a
  misleading parent start scheduler. Rebuild consumers using these
  sender types or their operation storage requirements.

- Expose the value completion scheduler of `flow::execution::dispatch` and
  add the forwarding [get_vector_scheduler](docs/api/execution-v2.md)
  query for an explicit vector view or the current vector scheduler.
  Rebuild consumers that depend on the dispatch sender type or its attributes.

- Add an opt-in [paired probe selector](docs/api/cpu.md#adaptive-probe-selection)
  for demand-only AVX2 probes. The caller owns feedback and chooses one
  immutable kernel before admission. Thresholds, votes, dwell and the task
  latency guard are explicit parameters. The private
  [benchmark](benchmarks/probe-budget/README.md) calibrates them jointly
  with admission rates and bursts. Existing defaults are unchanged.

- Prototype Flow 1.8.0 [CPU primitives](docs/api/cpu-primitives.md),
  opt-in [task traffic accounting](docs/api/runtime.md#fixed-cpu-admission)
  and two new [registered CPU kernels](docs/api/cpu.md).
  Use `runtime_config::require_task_charge` to reject unpriced useful CPU
  tasks before accepting a managed graph. Existing defaults are unchanged.
  Rebuild all linked libraries, installed consumers and providers together.
  Task descriptors, traces, runtime storage and vector operation layouts
  can change size. Query storage requirements for the new build.

- Expose a proven common completion scheduler through nested `starts_on`
  and packing adapters. Ambiguous channels retain their individual
  signature routes without publishing a common scheduler. Check domain
  rewrites before reusing a packed route and allow a nonthrowing internal
  proof for the complete group if public forwarding is unavailable. Rebuild
  consumers because the new query can affect overload selection.

- Preserve a proven common delivery scheduler when packing values or
  stops outside `starts_on`. Ambiguous first-hop cancellation still
  masks the parent start scheduler. Fix Clang instantiation of parallel
  bulk operations during child environment discovery. Rebuild consumers
  of the affected templates.

- Fix [scheduler provenance in nested handlers](docs/api/execution-v2-inventory.md#scheduler-provenance-in-a-nested-let-sender)
  in Flow 1.7.3. Stop conversion, default bulk loops, launch and synchronous
  replacements preserve provable completion sites. Ambiguous completions,
  including asynchronous fan-in, mask the parent's start scheduler.
  Rebuild consumers of the changed templates. Use an explicit transfer
  or a local environment property when the handler needs a known scheduler.

- Fix [scheduler inheritance through packing and dynamic replacement](docs/api/execution-v2-inventory.md#scheduler-provenance-in-a-nested-let-sender)
  in Flow 1.7.2. `into_variant` and `stopped_as_optional` preserve proven
  completion sites. A nested `let_*` can no longer inherit the caller's
  `get_start_scheduler` for outputs that may move to another resource.
  Use `continues_on` to choose a destination or `write_env` to supply a
  local property. Rebuild consumers of the changed templates.

- Fix [scheduler inheritance](docs/api/execution-v2-inventory.md#scheduler-provenance-in-a-nested-let-sender)
  in Flow 1.7.1. Mapped completions keep their proven scheduler. When
  several possible origins collide, a nested `let_*` sender can no longer
  use an unrelated parent `get_start_scheduler`. Code requiring that query
  may need an explicit destination or a local `write_env` property.
  Rebuild consumers of the changed templates.

- Add [`signature_scheduler_t`](docs/api/execution-v2-inventory.md#experimental-signature-scheduler-attributes)
  for senders whose completion scheduler depends on the argument types.
  This addition raises the package minor version to 1.7. Rebuild consumers
  of the changed templates. Fix receiver environment access when connecting
  `continues_on` around nested `write_env` and `let_error` senders.

- Add [subscription-based flattening](docs/api/bounded-consume.md#flattening-through-subscribe),
  `flat_map`, the `merge_each` pipe closure and explicit `sequence_env`
  query projection. These extensions raise the package minor version to 1.6.
  Rebuild consumers of the changed header templates together.
- Improve mixed operator discovery and evaluate domain chains through 255
  calls in one expression. Some previously rejected operands now infer sender
  signatures. See the [remaining limits](docs/api/execution-v2-inventory.md#installed-parity-audit)
  for promise lookup, overload resolution and longer chains.

- Prototype [sequence metadata, bounded composition and asynchronous
  commit](docs/api/bounded-consume.md#experimental-composition). Pull ACKs
  may be error-only or stopped-only. The commit error phases are additive.
  Add serial subscription adaptors, erased sources, nested quotas,
  shared merge limits, asynchronous windows, owned reduction and
  scheduler-driven retries. Existing overloads remain available.
  See the [installed audit](docs/api/execution-v2-inventory.md#installed-parity-audit)
  for the portable discovery and domain lifetime limitations.

- Add [sequence subscriptions](docs/api/bounded-consume.md#sequence-senders),
  weighted reservations, ordered commit, caller-backed slots, scheduler
  admission and shared semaphore admission. The count-only overload remains
  available. These additions raise the package minor version to 1.5.
- Correct [promise lookup](docs/api/execution-v2-inventory.md#awaitable-discovery)
  for invalid `await_transform` calls. Final classes, unions and promises
  with virtual destructors that lack this name need the explicit
  `flow::execution::promise_without_await_transform` opt-in for identity
  discovery.

- Add [`flow::execution::bounded_consume`](docs/api/bounded-consume.md)
  with a fixed window, typed errors and drain on cancellation. Retained
  extension controls now forward child retirement across the public and
  native execution boundary.

- Evaluate groups of domain transformations as nested calls. This preserves
  direct initialization and temporary lifetimes for overloaded and templated
  consumers within one expression. Temporaries bound to constructor default
  arguments of stored outer domains now survive through the final call.
  Longer chains still run, but a boundary
  between expressions can introduce a move or shorten an argument lifetime.
  See the [remaining differences](docs/api/execution-v2-inventory.md#domain-transformation-diagnostic-boundary).

- Add `flow::execution::get_scheduler_allocator`. Tasks keep an exact
  start scheduler match and consult the receiver environment for an
  allocator when they need to construct a scheduler. On both query paths,
  a const result must support allocation through a const object. For
  allocators with non-const operations, return a value or borrow a
  mutable allocator with `std::ref`.

- Add `flow::execution::async_semaphore` and lazy `async_acquire` in the
  extensions header. Move-only permits return capacity on reset or destruction.
  Nested permit returns and closes drain queued completions on the same thread
  with bounded stack depth. A nested call can return before its callback runs.
- Use one receiver allocation for hosted `deliver_on_preserving` control and
  packet storage. Support checked caller storage for nonthrowing connections.
  Retained delivery errors keep the reservation busy. Rebuild consumers and
  plugins together because the private storage in `delivery_error` changed layout.
- Recognize nonthrowing allocator-aware captures when checking whether a
  continuation or immediate sender can connect in caller storage.
- Check completion routes against the signatures of immediate senders,
  continuations and `continues_on` across execution profiles. A cv-qualified
  class result such as `const T` now advertises `const T&&` so a throwing
  copy during transfer has an error channel. Update exact signature checks.

- Add optional Linux Ninja Release presets for GCC and Clang with mold
  or Wild. The existing presets and installed targets keep their defaults.
  Add a separate compatibility workflow for BFD, mold and Wild with
  native builds, LTO and individual sanitizers.

- Order hosted mutex unlocks and bounded queue readiness updates before
  atomic notifications to work around missed wakeups in libstdc++
  (GCC PR127757). Rebuild clients that use these headers.

- Complete the breaking Flow rename under a one-time exception to the
  deprecation policy. Use `flow` for resources, `flow::graph` for managed
  DAGs and `FLOW_*` for public macros, options and environment variables.
  Request the `graph` component, include `<flow/graph.hpp>` and link
  `flow::graph`. Regenerate recipes under `flow_generated`.
- Rebuild all hosts and plugins together. The registry exports
  `flow_execution_register_profile` and the guard defines
  `flow_execution_profile_anchor`. Provider v1 retains its layout and
  callbacks and now exports `flow_task_provider_query_v1`.

- Rename Sched-Flow to Flow. Consumers now use `find_package(flow CONFIG
  REQUIRED)`, link `flow::` targets, and include headers under `<flow/...>`.
  Update package path overrides to `flow_DIR` and rebuild consumers and
  plugins against the renamed libraries.

- Reject failed C++26 completion-signature queries used as constants in
  Clang compatibility mode. Code that consumed a private status as a
  successful constant must use `sender_in` and `dependent_sender` instead.
  Strict discovery preserves thrown exceptions and corrects the deduced
  type of rejected queries. Both C++26 profiles now follow the
  documented discovery order for `when_all`, `let_*` and `continues_on`.

- Linux execution builds now require linker support for `-z nodelete`.
  Loaders honoring this flag retain the shared registry after all plugins
  close. A later incompatible profile using that registry now aborts even
  after a full plugin unload. Only the registry is pinned. Its internal
  selector rejects invalid IDs and reads the selected ID on repeated calls.
  Guard symbols, profile IDs, SONAME and consumer language requirements
  remain unchanged.

- Add a portable C++23 execution profile and explicit C++26 strict and
  Clang/libc++ compatibility profiles. Rebuild libraries and consumers
  together when changing profiles; incompatible profile guards add a
  startup check to each translation unit that includes execution, and
  even inline-only users must link the execution target. Execution now
  depends on a deployable first-party shared profile registry. The portable
  domain path supports aggregates with two through sixteen bindings.
  Across profiles, tuple tag discovery conservatively rejects final or
  polymorphic ADL-only senders and types with a member named `get` that
  prevents proving ADL selection.

- Correct `continues_on` stopped placement queries for ref-sensitive
  senders and ref-qualified target scheduling. A query is omitted when
  some supported sender category cannot stop or its placement is unknown.
- Suppress implicit error and stopped placement queries for parallel,
  hosted pool, runtime I/O and manual schedulers, whose rejection can
  complete on the submitting agent. This first-party policy deviates from
  N5050 [exec.get.compl.sched]/5.2 and [exec.get.compl.domain]/2.4 while
  LWG 4657 remains open.
- Qualify completion queries for the named and hosted loops, inline,
  task, signal and unstoppable schedulers by channel. Manual immediate
  and timed senders expose the context for value. Erased schedulers omit
  implicit completion placement and still support an explicit receiver
  environment's current-scheduler property. Code that assumed an
  unconditional completion query may need a constrained call.

- Breaking change. Rebuild all components and consumers in a clean prefix.
  Use `<flow/execution.hpp>` with `flow::execution` (C++26).
  Replace both execution namespaces and both wait namespaces with
  `flow::execution`. Remove the `v2/` segment from hosted and runtime includes.
  Custom leaves must use `sender_tag`, `receiver_tag`, `operation_state_tag`
  and static consteval completion discovery. The C++23 protocol and wait
  implementation are private. Their headers and symbols have no stability
  guarantee. Native scheduler handles enter pipelines via `enqueue`.
  File and socket senders now compose directly with unified algorithms.
  Use the hosted binding for timed contexts and vector dispatch and
  `<flow/execution/extensions.hpp>` for cleanup, split, queue, time,
  handoff, erasure and checked storage. Use `just()` for empty success
  instead of zero-child fan-in. Invalid wait results are hard errors.
  See [the migration guide](docs/api/execution.md).

- Add an opt-in Clang 23.1/libc++ compatibility profile for
  `flow::execution`. See [the execution guide](docs/api/execution-v2.md#clang-231-with-libc).

### Upgrade from 0.x to 1.0

- Rebuild the library and every consumer translation unit against the same
  installation, using a single C++ standard library per binary interface.
  The hosted and v2 `run_loop` storage layouts and private v2 wait-assist ABI
  changed during 0.x development.
- Query runtime backing size and alignment again with the same configuration
  passed to startup. Recompute sizes for checked caller-backed connections
  from the installed headers. Replace backing if those requirements changed.
- The 1.x source compatibility contract covers documented public declarations
  and supported forms. Designated aggregate initializers use the documented
  field names. The contract preserves existing members and defaults and
  permits trailing defaulted members. Aggregate decomposition that depends on
  the number of members and binary layouts can require coordinated changes.
- Feature manifests, flow descriptions, kernel manifests and the provider
  interface carry separate versions. Within a schema version, existing fields
  retain their meaning and optional data may be added where that schema
  permits it. Use the version-specific decoder for strict benchmark evidence
  formats.
- The [C task-provider ABI v1](docs/api/provider.md) covers the versioned entry
  point, manifest, ownership and callback lifetime. Load a matching provider
  and keep it available through registration and the last retained callback.
- The package now exposes explicit `COMPONENTS core` and lists the installed
  public memory headers in the feature manifest. The package includes its
  Apache 2.0 license text.

- Reject unrepresentable allocation sizes in `system_resource` before
  invoking the system allocator, including in instrumented builds.
- Reject inferred v2 awaitable connections when the predicted value
  completion under the connection promise disagrees with the advertised
  signature. This also covers the direct sender fallback in
  `with_awaitable_senders`.
- Forward the declared error payloads from CPU `dispatch` and runtime
  `when_quiescent` to receivers that accept the payload by rvalue reference.
- Filter completion scheduler queries after dependent work and recovery.
  C++23 closure-form `on` uses the receiver's current scheduler when no
  value-completion scheduler is available. The opt-in v2 profile also
  filters completion domain queries.
- Rotate through ready runtime I/O scheduler slots so immediate work
  cannot indefinitely delay an accepted timer or another immediate operation.
- Wake nested v2 `sync_wait` on local or default pool events. Rebuild the
  library and consumer translation units together because the v2
  `run_loop` layout and private wait-assist ABI changed.

- Run v2 `parallel_scheduler` on persistent hosted task workers with bounded
  adaptive bulk ranges and cooperative nested v2 waits. A full default queue
  reports a schedule error.

- Add opt-in [first-party C++26 execution](docs/api/execution-v2.md) with an
  independent sender and receiver protocol, typed composition, run loop,
  and synchronous waits. The C++26 target requires constant-evaluation
  exceptions with the selected compiler and standard library. The hosted
  component submits to the existing loop and worker pool. Native builds also
  offer I/O scheduling and managed flow submission with owning reports. The
  opt-in profile also includes policy-taking bulk, counting scopes, coroutine
  interoperation, tasks and a replaceable parallel scheduler. Enable it with
  `FLOW_ENABLE_EXECUTION` and use the `execution`, `execution_hosted`
  and `execution_runtime` components. Its headers live under
  `flow/v2/` and its namespaces are `flow::v2::execution`
  and `flow::v2::this_thread`.

- Discover tags on decomposable aggregate senders, dispatch bulk through
  `task_scheduler`, and support custom task stop sources with disengaged
  tokens. Use native coroutine overload resolution when awaiting directly
  through `with_awaitable_senders`.

- Version the managed lifecycle benchmark receipts. Add a complete batch
  scope that confirms runtime tails, alongside the caller-visible and
  shutdown timings. Refresh runtime backing size queries when rebuilding.

- Add `runtime::submit_flow(runtime_flow_submission_view)` and copyable
  `runtime_flow_report` and `runtime_flow_failure` results. Sender continuations
  can reuse the managed slot. Raw callbacks retain their original timing.
  Rebuild consumers and query runtime backing sizes again.
- Recognize user pipe closures even when they shadow the inherited alias.
  Forward I/O scheduling errors as declared for checked transitions.

- Settle empty hosted scheduling segments within their admission turn
  while delivering receivers outside the worker fabric gate.

- Use a mutex and condition variable for hosted `run_loop` waits to
  keep queue and finish notifications synchronized. The private storage
  layout changed. Rebuild translation units that use the loop.

- Add opt-in adaptive scheduler cache credit with worker and shared resources,
  pressure handling, and backlog diagnostics.

- Add an opt-in cache budget domain for allocator resource slots.

- Add a scheduler resource allocation origin query.

- Expose the calling thread’s bound worker resource.

- Add opt-in worker resource maintenance for runtime-owned CPU lanes.

- Add opt-in bounded hosted worker resource maintenance.

- Add optional bounded scheduler extent allocations and explicit incremental pressure relief.

- Add an opt-in shared fixed scheduler memory resource with system fallback.

- Add an owner-bound worker memory resource with remote deallocation.

- Add a typed object pool adapter for resource-backed object storage.

- Add opt-in [memory resource bindings](docs/api/memory-execution.md) for
  scheduled senders and scope spawning.

- Add a retained standard allocator adapter for shared resource lifetimes.

- Add reusable aligned vector buffers backed by prepared arenas.

- Add bounded scratch and flow memory resources with explicit lifetime guards.

- Add memory resource, system fallback, and standard and PMR adapters.

- Add [CPU placement policies](docs/api/runtime.md#cpu-placement) for the
  managed Linux runtime. Callers can select one worker per physical core or
  per logical CPU, with one active-work permit shared by each core's siblings.
  Report online eligibility and last-level cache groups, and accept optional
  I/O and callback-retirement CPU pins.

- Export the `cpu` package component as `flow::cpu`, sharing the
  hosted CPU backend. List the supported STATIC profile and its revision
  in the installed feature manifest.

- Arbitrate managed vector stop against CPU admission before charging
  the segment, and report stopped when a committed segment skips its body.
- Preserve the managed vector cancellation reason when CPU retirement
  outruns the I/O owner's shutdown snapshot.
- Preserve the first cancellation reason for managed CPU tasks and their
  successors when the CPU worker sees stop before the I/O owner.

- Add opt-in [fixed CPU admission](docs/api/runtime.md#fixed-cpu-admission)
  to the managed runtime. Existing startup functions still observe modeled
  traffic without limiting it.

- Add [checked scope join preparation](docs/api/scope.md) to reject
  identifiable enclosing-scope dependencies before starting a join.

- Add `runtime::shutdown_status()` so external coordinators can inspect
  outstanding obligations after their deadline and distinguish them from
  published execution quiescence.

- Add a [versioned native CPU task provider ABI](docs/api/provider.md) to
  the managed runtime. An accepted provider task keeps its registration
  alive through completion return, and early application unload is refused.

- Add capability-only Linux io_uring startup for FILE, fixed registration,
  polling, NET, direct accept, segmented bundles, and the managed runtime.
  Use `file_context::start_polling_with_capabilities()` for polling and
  `linux_uring_context::start_with_capabilities()` or
  `start_direct_accept_with_capabilities()` for NET. Existing pinned forms
  retain their signatures and compare both strings against the running kernel.
- Add a [hardware zero-copy receive readiness query](docs/api/hardware-receive.md)
  and a dedicated opt-in TCP receive service to the optional Linux io_uring
  target. Activation requires a live interface and queue plus deployment
  authorization and an independent device-release callback. Ordinary NET
  receive remains the default.
- The installed `features.json` no longer publishes
  `tested_exact_baseline_tuples`, `qualified_polling_profiles`, or
  `tested_polling_fixtures`. `interface_baseline` now identifies the Linux
  io_uring interface. Use `runtime_validation` and the live startup result
  for provider availability; use the [lab inventory](docs/platforms/lab-inventory.md)
  for evidence about a named fixture. `polling_options` and the segmented
  bundle budget keys are the preferred names; the older
  `development_polling_options` and `named_*` budget keys remain aliases.
- Add opt-in direct multishot TCP accept. Finite batches retire their two
  fixed slots before reuse and
  return ordinary socket handles with explicit absence of peer metadata.
  One-shot `accept` remains available with peer metadata.
- Add opt-in whole-table fixed-buffer cloning for Linux FILE.
  The new ring gets local tokens and retains the shared backing
  independently. The paired rings reject overlapping fixed transfers when
  either writes to the shared bytes. Default startup is unchanged.

- Add explicit fixed-file and fixed-buffer registration for the installed
  Linux FILE provider. Registrations use
  ring-local generations, bounded leases, and tagged retirement. Both
  profiles remain disabled by default.

- Add opt-in adaptive prefetch for managed CPU probes, with separate
  queue/service windows that expire across owner gaps, an eligible
  deadline miss rate, bounded dwell and rollback, and reasoned status
  and trace events. `runtime_config`, `runtime_metrics`, and
  `runtime_trace_event` add trailing fields; structured bindings must
  account for the added members.
- Expose managed-runtime offer and latency metrics, live ledger samples
  and bounded per-lane traces with explicit loss counts.
  Ledger readers do not hold scheduling locks. Add bounded per-producer
  submission traces and optional off-path Linux memory and perf samples.
  `runtime_config` adds a trailing sampler field; structured bindings
  must account for the added member.
  Runtime creation rejects a sampler object that overlaps its execution
  backing.
- Add opt-in TCP multishot and incremental receive development probes to
  the installed Linux stream API. One-shot receive remains the default.
- Add opt-in [transport services](docs/api/transport.md) with authenticated
  TLS, bounded DNS and candidate racing, and lease-backed framed messages.
- Add experimental TCP send and receive bundles to the Linux networking
  development probe, with ordered receive slices and retained short-send
  suffixes. Production startup keeps bundles disabled.
- Add opt-in TCP `SEND_ZC` to the Linux networking development probe.
  Borrowed and owning senders complete only after payload retirement.
  `socket_options` has a new trailing preference field; structured bindings
  must account for the added member.
- Dispatch caller-declared FLOW plans through `flow::runtime` with
  per-node CPU, registered vector, control, and native FILE bindings.
- Add `flow::runtime` for a caller-backed managed buffered FILE →
  registered AVX2 affine → FILE pipeline, timed I/O-owner scheduling, and
  coordinated shutdown. Supports caller-driven and explicitly authorized
  runtime-owned agents; result leases can outlive joining and destruction.
- Add [Linux receive and accept streams](docs/api/net.md) with cancellable
  `next` consumers, bounded one-shot prefetch, and retained receive chunks.
- Add the optional `<flow/ext/bulk.hpp>` policy-bearing sender
  adaptors, with a bounded serial fallback and checked caller-backed forms.
- Add core `when_all`, `when_all_with_variant`, `split` and `bulk`.
  Fan-in drains its children before delivery, `split` uses its shared source
  environment for result storage and signatures (ERR-C05), and core `bulk`
  treats a negative signed shape as an empty index range. Checked STATIC
  connections and shared split backing support nonthrowing compositions.

- Add `<flow/ext/cleanup.hpp>` via `flow::extensions`, with
  environment overrides, proposal-style `finally`, guaranteed
  `finally_always`, and owned `with_resource` cleanup. Checked nonthrowing
  forms support caller backing with exceptions disabled.
- Add the relocatable `flow` CMake package with the C++23
  `flow::core` target, version header, and package manifests.
- Add `flow::memory` for bounded, caller-backed root storage reservations
  and reuse-unit leases, including conservative one-hop imports across roots.
- Add checked arena preparation and execution-independent reclamation for
  leases returned after agent shutdown. Linux also supports native arena
  preparation and an explicitly configured maintenance service.
- Add the stop-token vocabulary and allocation-free in-place stop state
  in `<flow/stop_token.hpp>`.
- Add the member-based sender/receiver leaf protocol in
  `<flow/execution.hpp>`, including stable construction of immovable
  operation states, completion tags, and scheduler and signature checks.
- Record R10-NC23 amendment A1 for `set_value` and `set_error`: object
  prvalues are forwarded as xvalues. A receiver can accept an immovable
  payload by reference; immovable `connect` results still use direct
  construction. The feature manifest lists A1 under the partial execution
  module.
- Add `flow::graph` for caller-backed managed DAG validation, storage
  reservations, and bounded descendant rights during root-gate drain.
- Add the optional [Clang recipe analyzer](docs/compiler.md) for checked
  FLOW descriptions and built-in kernel manifests. Ordinary C++ registration
  and flow descriptions remain available without compiler tooling.
- Extend FLOW description schema 2 with opt-in live lease transfers, and
  Clang annotation schema 2 with checked named byte ranges. Existing
  four-field `flow::access` and two-field `flow::binding` aggregate
  initializers still borrow; code that destructures these aggregates by
  arity must account for the added fields.
- Add `inline_scheduler`, `manual_execution_context` and the caller-driven
  `run_loop` in `<flow/hosted.hpp>`, with manual timers, work-limited
  driving and exceptions-disabled forms. The run loop reads stop from the
  receiver environment and preserves finish-before-run (ERR-C03 and ERR-C04).
- Add R10-NC23 sender domain selection, transformation and algorithm
  dispatch; profile-limited sender decomposition; environment queries;
  and completion-signature transforms and type traits.
- Add `flow::io` for portable I/O results, generation-aware
  identities, checked memory lease ranges, and IPv4/IPv6 endpoint values.
  These facilities are usable with exceptions disabled and require no I/O
  provider.
- Add the optional installed `flow::linux_uring` target and
  [FILE senders](docs/api/files.md) for positional and direct transfers,
  owned reads, and close. A caller-driven context adopts regular files.
  Exact/all transfers preserve range ordering and report aggregate progress.
- Add file-local `sync_data` and `sync_all` durability fences to the Linux
  FILE provider. They cover queued writes and keep covered failures sticky.
- Add explicit Linux FILE SQPOLL and io-wq ceiling opt-ins for the A3
  host tuple. Minimum-wait batching and IOPOLL remain available as probes.
  A4 verifies the named IOPOLL probe with an NVMe/ext4 guest fixture.
- Add explicit sender, receiver and scheduler erasure in
  `<flow/ext/erased.hpp>`, with declared receiver queries and stable
  operation storage. Checked caller-backed connections support
  exceptions-disabled consumers. The erased hosted `connect` members
  allocate after the ordinary outer domain transform.
- Add `just`, `just_error`, `just_stopped`, `read_env` (ERR-C01), `then`,
  `upon_error` and `upon_stopped`, with pipeable continuation closures and
  constrained exceptions-disabled forms.
- Record R10-NC23 amendment A2 for inline senders: `sender_in` and
  `completion_signatures_of_t` preserve the receiver environment's exact
  category. The standalone signature CPO forwards rvalues as xvalues.
- Add `flow::hosted` and its bounded `fixed_thread_pool`. Task and
  vector-placement scheduling views use the same worker threads.
- Add opt-in `TRY-SCHEDULE` for the audited Linux x86-64 provider. Its
  caller-owned slot delivers either inline success or terminal `would_block`
  using the fixed atomic-result receiver and `never_stop_token`.
- Add `into_variant`, `stopped_as_optional` and `stopped_as_error` in
  `<flow/execution.hpp>` and the `flow::this_thread` waits in
  `<flow/sync_wait.hpp>`. Variant wait checks the normalized sender
  (ERR-C06); optional normalization checks the forwarded child (ERR-C07).
- Add `let_value`, `let_error`, `let_stopped`, `starts_on`, `continues_on`,
  `schedule_from`, and both forms of `on` for exception-enabled consumers.
- Add checked STATIC preparation for nonthrowing dependent operations and
  execution transitions with explicitly supplied caller backing.
- Add `<flow/cpu.hpp>` to `flow::hosted`: register built-in
  affine and indexed-probe kernels and dispatch finite vector segments on an
  opt-in Linux x86-64 pinned pool. Ordinary vector-view scheduling still
  accepts arbitrary callables; registered kernels require a certified ISA
  and OS execution domain.
- Add FIFO bounded queues in `<flow/ext/queue.hpp>` with asynchronous
  handoff, capped connection and delivery state, and checked caller-backed
  forms. Use the `extensions` package component (`flow::extensions`).
- Add `<flow/ext/scope.hpp>` to `flow::extensions` for counted
  scopes, asynchronous join and eager spawning. Checked caller-backed forms
  support exceptions-disabled consumers and independent future caches.
- Add `<flow/ext/time.hpp>` to `flow::extensions` for monotonic
  manual timers, first-terminal races, timeouts, and bounded-stack repetition.
  Nonthrowing forms support checked caller backing with exceptions disabled.
- Add hosted `flow::ext::deliver_on_preserving` in
  `<flow/ext/handoff.hpp>` via `flow::extensions`. A typed
  delivery error retains the original owned source outcome and scheduling
  cause after operation destruction.
- Add ordinary Linux socket senders and asynchronous handle setup in
  `<flow/linux_uring/net.hpp>` via the optional `linux_uring` component.
  TCP lanes, datagrams, and one-shot accept use the checked io_uring provider.
- Add explicit FILE minimum-wait batching with a separate native issuer.
  The caller continues to adopt control and deliver receivers; native
  cancellation can wait until the data issuer's next turn. `polling_options`
  and `polling_capabilities` add trailing fields.
