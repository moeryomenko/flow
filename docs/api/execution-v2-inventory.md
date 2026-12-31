# C++26 execution clause inventory

The C++26 baseline is WG21 N5050, the June 2026 text used for the C++26
DIS. The source pin is `8ab1a9b574d97fea3809a2885c7f41f5d60b93f6`
(`n5050`). This inventory concerns the unified migration against Flow
`81851890b0ed93e469f07634f4d9dcba06c753b6`. Existing P-series IDs identify
the original clause checks. Test names and open requirements below describe
the migration evidence. [Pinned source](https://github.com/cplusplus/draft/blob/8ab1a9b574d97fea3809a2885c7f41f5d60b93f6/source/exec.tex) · [Editors’ report](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2026/n5051.html)

For scheduler allocator selection, the additional baseline is
[P4453R1 §2](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2026/p4453r1.html),
adopted for the second C++26 DIS by
[N5071 LWG Poll 1](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2026/n5071.html).

- Standard execution, environment and stop vocabulary uses `flow::execution`.
- Both `std::this_thread` wait CPOs map to `flow::execution`.
- Standard execution policies and policy traits are imported by identity.
  No vendor sender or receiver type identity is claimed.
- Header locations are relative to `include/flow/`. Source paths are
  relative to the repository.

| Clause | Spelling | Implementation | Compile checks | Behavior checks | Status | Deviation |
| --- | --- | --- | --- | --- | --- | --- |
| execpol.type | `std::is_execution_policy[_v]` | `<execution>` | P16-M6 policy and non-policy | P16-M6 policy selection | Standard library | — |
| execpol.seq / par / parunseq / unseq / objects | `std::execution::{sequenced_policy, parallel_policy, parallel_unsequenced_policy, unsequenced_policy, seq, par, par_unseq, unseq}` | `<execution>` | P16-M6 all policies and invalid policy | P16-M6 policy execution | Standard library | — |
| exec.fwd.env | `forwarding_query_t`, `forwarding_query` | detail/execution/queries.hpp | P02 query type and fallback | P02 forwarding barrier | Implemented | — |
| exec.get.allocator | `get_allocator_t`, `get_allocator` | detail/execution/queries.hpp | P02 allocator and missing query | P02 property precedence | Implemented | — |
| exec.get.scheduler.allocator / task.state ¶4 | `get_scheduler_allocator_t`, `get_scheduler_allocator` | detail/execution/queries.hpp, detail/execution/task.hpp | `task-scheduler-allocator` checks forwarding, invalid queries and constructor viability | Exact match, constructor priority, allocator identity, cancellation and retirement | Partial | The expression type retains cv-qualification on both query paths. A malformed dedicated query prevents fallback. Flow diagnoses unusable initialization at connection. |
| exec.get.stop.token | `get_stop_token_t`, `get_stop_token`, `stop_token_of_t` | detail/execution/queries.hpp | P02 default and P03 invalid token | P11 stop sampling | Implemented | — |
| exec.get.env | `get_env_t`, `get_env`, `env_of_t` | detail/execution/queries.hpp | P02 borrowed and empty environment | P02 noncopyable environment | Implemented | — |
| exec.get.domain | `get_domain_t`, `get_domain` | detail/execution/queries.hpp | P14 domain and missing query | P14 transformation trace | Implemented | — |
| exec.get.scheduler | `get_scheduler_t`, `get_scheduler` | detail/execution/queries.hpp | P06 scheduler and missing query | P06 current scheduler | Implemented | — |
| exec.get.start.scheduler | `get_start_scheduler_t`, `get_start_scheduler` | detail/execution/queries.hpp | P06 scheduler and missing query | P06 start scheduler | Implemented | — |
| exec.get.delegation.scheduler | `get_delegation_scheduler_t`, `get_delegation_scheduler` | detail/execution/queries.hpp | P06 scheduler and missing query | P05 wait delegation | Implemented | — |
| exec.get.fwd.progress | `forward_progress_guarantee`, `get_forward_progress_guarantee_t`, `get_forward_progress_guarantee` | detail/execution/queries.hpp | P06 query, default and invalid result | P06 agent and progress | Implemented | — |
| exec.get.compl.sched | `get_completion_scheduler_t`, `get_completion_scheduler` | detail/execution/scheduler.hpp | P06 public pairs and absent channel | P06 actual completion agents | Partial | Loop and installed adapter query pairs covered. See LWG 4657 below. |
| exec.get.compl.domain | `get_completion_domain_t`, `get_completion_domain` | detail/execution/scheduler.hpp | P06 public pairs and fallback | P14 domain dispatch | Partial | Bounded bindings suppress implicit error/stopped domain fallback; see LWG 4657 below. |
| exec.get.await.adapt | `get_await_completion_adaptor_t`, `get_await_completion_adaptor` | detail/execution/awaitable.hpp | P16-M7 available and unavailable adaptor | P16-M7 coroutine completion | Implemented | — |
| exec.domain.indeterminate | `indeterminate_domain` | detail/execution/domains.hpp | P14 indeterminate domain detection | P14 resolved transform | Partial | Standard common-type customization is absent under the namespace restriction. |
| exec.domain.default | `default_domain` | detail/execution/domains.hpp | P14 default rule selection | P14 default dispatch | Implemented | — |
| exec.sched | `scheduler_tag`, `scheduler` | detail/execution/protocol.hpp | P02 custom scheduler and P03 invalid scheduler | P06 equality and progress | Implemented | — |
| exec.recv.concepts | `receiver_tag`, `receiver`, `inlinable_receiver` | detail/execution/protocol.hpp | P02 final versus modeled receiver, P03 incompatible receiver | P04 terminal-entry destruction | Implemented | — |
| exec.set.value | `set_value_t`, `set_value` | detail/execution/protocol.hpp | P02 void and noexcept, P03 invalid receiver category | P04 value delivery | Implemented | — |
| exec.set.error | `set_error_t`, `set_error` | detail/execution/protocol.hpp | P02 typed error, P03 invalid channel | P04 error delivery | Implemented | — |
| exec.set.stopped | `set_stopped_t`, `set_stopped` | detail/execution/protocol.hpp | P02 void and noexcept, P03 invalid channel | P04 stopped delivery | Implemented | — |
| exec.opstate | `operation_state_tag`, `operation_state`, `start_t`, `start` | detail/execution/protocol.hpp | P02 immovable state, P03 rvalue start | P04 start and destruction | Implemented | — |
| exec.snd.concepts | `sender_tag`, `enable_sender`, `sender`, `sender_in`, `dependent_sender` | detail/execution/protocol.hpp | P02 opaque sender and P15 invalid and dependent senders | P01 external sender | Partial | Inferred awaitables and profile-dependent exception discovery. See [Signature discovery profiles](#signature-discovery-profiles) and [Awaitable discovery](#awaitable-discovery). |
| exec.snd.concepts | `value_types_of_t`, `error_types_of_t`, `sends_stopped` | detail/execution/protocol.hpp | P02 exact alternatives, P15 empty versus empty tuple | P05 matching channels | Partial across profiles | See [Signature discovery profiles](#signature-discovery-profiles). |
| exec.snd.concepts | `tag_of_t` | detail/execution/scheduler.hpp | P14 expression, aggregate and opaque tags | P14 routing | Implemented on GCC and Clang | Structured-binding packs cover aggregate tags, including inherited and reference members. The available frontend binding-size query rejects anonymous unions and members in multiple classes before domain discovery. Compilers without the query use ordinary aggregate binding and may diagnose such a sender during instantiation. |
| exec.snd.transform | `transform_sender` | detail/execution/domains.hpp | P14 transformed categories, exception specifications and rejected recursive transforms | P14 fixed point order | Partial | See [Domain transformation diagnostic boundary](#domain-transformation-diagnostic-boundary). Cross-product of all adaptor attributes is open. |
| exec.snd.apply | `apply_sender` | detail/execution/domains.hpp | P14 default/custom dispatch and unavailable application | P05 wait dispatch | Implemented | — |
| exec.getcomplsigs | `get_completion_signatures`, `completion_signatures_of_t` | detail/execution/protocol.hpp | P15 explicit or absent environment, malformed result and cv/ref | P14 no execution on inspection | Partial | Static customization precedes inferred awaitable signatures. See [Signature discovery profiles](#signature-discovery-profiles) and [Awaitable discovery](#awaitable-discovery). |
| exec.connect | `connect_t`, `connect`, `connect_result_t` | detail/execution/protocol.hpp | P02 exception consistency and P03 invalid connection | P01 external sender and P04 lifetime | Partial for inferred awaitables | Awaitable operations own frames and terminal entry may destroy them. See [Awaitable discovery](#awaitable-discovery). |
| exec.just | `just_t`, `just` | detail/execution/algorithms.hpp | P02 move-only and invalid copy | P04 lazy value | Implemented | — |
| exec.just | `just_error_t`, `just_error` | detail/execution/algorithms.hpp | P02 error argument and signature | P05 typed error recovery | Implemented | — |
| exec.just | `just_stopped_t`, `just_stopped` | detail/execution/algorithms.hpp | P02 stopped and invalid arguments | P05 stopped recovery | Implemented | — |
| exec.schedule | `schedule_t`, `schedule`, `schedule_result_t` | detail/execution/protocol.hpp | P02 valid and invalid schedule | P06 lazy scheduling and agent | Implemented | — |
| exec.read.env | `read_env` | detail/execution/algorithms.hpp | P15 present and absent query | P06 environment lookup | Implemented | — |
| exec.adapt.obj | `sender_adaptor_closure`, pipe operator | detail/execution/expression.hpp | P05 closure categories, invalid composition | P01 reuse and both pipe forms | Implemented | — |
| exec.write.env | `write_env` | detail/execution/algorithms.hpp | P02 environment and invalid input | P06 precedence and forwarding | Implemented | — |
| exec.unstoppable | `unstoppable` | detail/execution/algorithms.hpp | P02 stop-token type, invalid input | P11 stop suppression | Implemented | — |
| exec.starts.on | `starts_on_t`, `starts_on` | detail/execution/transitions.hpp | P06 valid and invalid target | P06 starting agent | Implemented | — |
| exec.continues.on | `continues_on_t`, `continues_on` | detail/execution/transitions.hpp | P06 valid and invalid target | P06 delivery agent | Implemented | — |
| exec.on | `on_t`, `on` | detail/execution/transitions.hpp | P06 two forms and missing origin | P06 restoration | Implemented | — |
| exec.schedule.from | `schedule_from_t`, `schedule_from` | detail/execution/transitions.hpp | P06 unary and invalid arity | P06 delivery resource | Implemented | — |
| exec.then | `then_t`, `then` | detail/execution/algorithms.hpp | P15 callable, return and exception alternatives | P05 value and exceptions | Implemented | — |
| exec.then | `upon_error_t`, `upon_error` | detail/execution/algorithms.hpp | P15 selected and untouched alternatives | P05 recovery | Implemented | — |
| exec.then | `upon_stopped_t`, `upon_stopped` | detail/execution/algorithms.hpp | P15 selected and untouched alternatives | P05 recovery | Implemented | — |
| exec.let | `let_value_t`, `let_value` | detail/execution/let.hpp | P15 returned sender and invalid function | P05 nested completion and lifetime | Partial across profiles | See [Signature discovery profiles](#signature-discovery-profiles). |
| exec.let | `let_error_t`, `let_error` | detail/execution/let.hpp | P15 returned sender and invalid function | P05 nested recovery | Partial across profiles | See [Signature discovery profiles](#signature-discovery-profiles). |
| exec.let | `let_stopped_t`, `let_stopped` | detail/execution/let.hpp | P15 returned sender and invalid function | P05 nested recovery | Partial across profiles | See [Signature discovery profiles](#signature-discovery-profiles). |
| exec.bulk | `bulk_t`, `bulk` | detail/execution/bulk.hpp | P16-M6 policies, shapes and callable constraints | P16-M6 coverage and failure | Implemented | Portable execution on the child value agent. |
| exec.bulk | `bulk_chunked_t`, `bulk_chunked` | detail/execution/bulk.hpp | P16-M6 chunk constraints | P16-M6 chunk coverage | Implemented | Default zero work skips the empty range. |
| exec.bulk | `bulk_unchunked_t`, `bulk_unchunked` | detail/execution/bulk.hpp | P16-M6 index and policy constraints | P16-M6 per-index coverage | Implemented | Portable execution uses one agent. |
| exec.when.all | `when_all_t`, `when_all` | detail/execution/fan-in.hpp | P05 valid, invalid and empty children | P11 cancellation and publication | Partial across profiles | See [Signature discovery profiles](#signature-discovery-profiles). |
| exec.when.all | `when_all_with_variant_t`, `when_all_with_variant` | detail/execution/fan-in.hpp | P05 alternatives and invalid children | P05 ordered variant values | Partial across profiles | See [Signature discovery profiles](#signature-discovery-profiles). |
| exec.into.variant | `into_variant_t`, `into_variant` | detail/execution/variants.hpp | P05 no value channel and alternatives | P05 variant construction | Implemented | — |
| exec.stopped.opt | `stopped_as_optional_t`, `stopped_as_optional` | detail/execution/variants.hpp | P05 single and incompatible values | P05 empty optional and value | Implemented | — |
| exec.stopped.err | `stopped_as_error_t`, `stopped_as_error` | detail/execution/variants.hpp | P05 valid and invalid error payload | P05 typed error conversion | Implemented | — |
| exec.associate | `associate_t`, `associate` | detail/execution/scope.hpp | P16-M6 valid and invalid association | P16-M6 close race | Implemented | — |
| exec.spawn.future | `spawn_future_t`, `spawn_future` | detail/execution/spawn.hpp | P16-M6 sender/token eligibility | P16-M6 discarded future and join | Partial | Early observer cancellation keeps the child and association alive until native child completion. |
| exec.sync.wait | `sync_wait_t`, `sync_wait` | detail/execution/wait.hpp | P05 one or several value alternatives | P05 result, stop and exception | Partial | Uses default domain when the completion-domain query is unavailable. |
| exec.sync.wait.var | `sync_wait_with_variant_t`, `sync_wait_with_variant` | detail/execution/wait.hpp | P05 variant and invalid input | P05 alternative results | Partial | Uses default domain when the completion-domain query is unavailable. |
| exec.spawn | `spawn_t`, `spawn` | detail/execution/spawn.hpp | P16-M6 sender/token eligibility | P16-M6 detach and retire | Implemented | — |
| exec.cmplsig | `completion_signatures`, `dependent_sender_error` | detail/execution/protocol.hpp | P15 valid, malformed and dependent signatures | P14 no execution on inspection | Partial across profiles | See [Signature discovery profiles](#signature-discovery-profiles). |
| exec.prop | `prop` | detail/execution/queries.hpp | P02 deduction and absent query | P02 property precedence | Implemented | — |
| exec.env | `env` | detail/execution/queries.hpp | P02 deduction and missing query | P02 left-to-right lookup | Implemented | — |
| exec.run.loop | `run_loop` | detail/execution/loop.hpp | P08 conditional signatures and invalid start | P08 FIFO, finite drain and retirement | Partial | See the stop lookup and stopped scheduler wording below. |
| exec.as.awaitable | `as_awaitable_t`, `as_awaitable` | detail/execution/awaitable.hpp | P16-M7 sender and awaiter selection | P16-M7 suspend and frame lifetime | Partial | Explicit customization takes precedence. An explicit sender with mixed operators can use sender adaptation even if a raw native await would succeed. |
| exec.with.awaitable.senders | `with_awaitable_senders` | detail/execution/awaitable.hpp | P16-M7 promise constraints | P16-M7 transform and stop | Implemented | — |
| exec.affine | `affine_t`, `affine` | detail/execution/awaitable.hpp | P16-M7 valid and invalid affinity | P16-M7 scheduler restoration | Implemented | — |
| exec.inline.scheduler | `inline_scheduler` | detail/execution/loop.hpp | P06 scheduler and signature checks | P06 no migration | Implemented | — |
| exec.task.scheduler | `task_scheduler` | detail/execution/task-scheduler.hpp | P16-M7 underlying scheduler and bulk signatures | P16-M7 dispatch, coverage, error and cancellation. `task-scheduler-allocator` covers allocator provenance and retirement. | Partial | Bulk uses the underlying scheduler domain. Stop-aware underlying schedule operations receive an in-place token. The erased schedule and task bulk use the supplied allocator for their shared foreign stop sources. Replacement-backend and preallocated-storage conformance remain to be qualified. |
| exec.task | `with_error`, `task` | detail/execution/task.hpp | P16-M7 value/error/environment constraints | P16-M7 stop, failure and ownership | Partial | Verified direct custom tokens, a custom source with a non-defaultable token, and synchronous frame retirement under a foreign stop request. For distinct tokens, a stoppable output needs a default-constructible source. A disengaged output must be default-constructible or available through `Source(nostopstate)`. |
| exec.scope.concepts | `scope_association`, `scope_token` | detail/execution/scope.hpp | P16-M6 valid and invalid models | P16-M6 association lifetime | Implemented | — |
| exec.scope.simple.counting | `simple_counting_scope` | detail/execution/scope.hpp | P16-M6 token and initialization | P16-M6 close and join | Implemented | — |
| exec.scope.counting | `counting_scope` | detail/execution/scope.hpp | P16-M6 token and initialization | P16-M6 close, cancellation and join | Partial | An active stop request delays join until the embedded source can be destroyed. |
| exec.par.scheduler | `parallel_scheduler`, `get_parallel_scheduler` | detail/execution/parallel-scheduler.hpp | P16-M8 scheduler and queries | P16-M8 concurrent submission | Partial | The default resource uses bounded hosted workers. Empty shapes and borrowed lvalues follow the portable adaptor rules in the API reference. See LWG 4657 for inline error/stopped delivery and the nonempty-environment query deviation. |
| exec.parschedrepl | `parallel_scheduler_replacement::{receiver_proxy, bulk_item_receiver_proxy, parallel_scheduler_backend, query_parallel_scheduler_backend}` | detail/execution/parallel-backend.hpp, src/execution/parallel-scheduler.cpp, src/execution/parallel-pool.cpp | P16-M8 backend and proxy requirements | P16-M8 replacement lifetime | Implemented | Verified static linking and independent replacement process on Linux. |
| stoptoken | `never_stop_token`, `inplace_stop_source`, `inplace_stop_token`, `inplace_stop_callback`, `stoppable_token`, `unstoppable_token`, `stop_callback_for_t` | detail/execution/queries.hpp | P02 native and shared token requirements, P03 invalid token | P11 callbacks and retirement | Implemented | — |
| Flow resources | `fixed_thread_pool`, `enqueue`, `as_scheduler` | `execution/hosted.hpp`, `execution/runtime.hpp` | `execution.consumer.hosted-pool`: task and vector are schedulers with unified senders and no claimed error or stopped completion scheduler | `execution.consumer.hosted-pool`: direct schedule, starts_on, then, wait and one-worker nested waits. `flow.execution.hosted` and `flow.execution.runtime`: inline rejection, typed errors, cancellation, concurrent delivery and terminal-entry destruction. | Partial | Explicit adapters share the existing resource storage. Read the completion-scheduler consistency issue and native dependencies below. |
| Flow resources | `submit_flow` | `execution/runtime.hpp` | `flow.execution.runtime`: consuming connect, invalid stop query, conditional noexcept | `flow.execution.runtime`: lazy admission, rejection, report and lease ownership, cancellation and early terminal delivery. The installed managed example uses an actual public pipeline. | Partial | Custom stop implementations require the documented callback contract. The source holds submission views until the native start call returns. |
| Flow resources | `get_memory_resource`, `with_memory_resource`, `schedule_with_resource` | `execution/memory.hpp` | `execution.consumer.memory-resource`: unified environment queries and typed schedule | `execution.consumer.memory-resource`: allocator identity, nested environment lookup and completion-scheduler forwarding. | Implemented for the listed bindings | Native C++23 memory helpers are still used by legacy consumers and fixtures. |

## Signature discovery profiles

**Partial.** The signature audit covers the implementation introduced at
`bebde81da853317cce4aa5972866000deafb9552`. Differential runs compared
`1ebd6dbfd03f50e994d7969a0de33fb363c73fba` with the patched code and test
tree `26c8027515c4d022ce8d4e33ce916da4856796a7` before documentation edits.
GCC 16.2.1 with libstdc++ and Clang 23.1.7 with libc++ passed the common
C++26 checks against source headers and separate installed packages.
The C++23 portable profile retains its previous discovery semantics.

- P15 protocol, algorithms, domains and fan-in cover cases 1–3, 5–8 and
  16–17. Case 2 uses the supported unary `into_variant(sender)` spelling.
  These checks exercise constant results, aliases, connection constraints,
  transformed categories, relay behavior and ordered failure propagation.
- Cases 4 and 14 distinguish exception-only dependency. Strict case 9
  checks the rejected expression's type. The installed consumer rejects
  direct and relayed failures and an invalid alias (10–12 and 15).
- Case 13 now rejects a non-sender domain result in dependent signature
  and connection probes. See the boundary and qualification matrix below.

See [C++26 signature discovery](execution-v2.md#c26-signature-discovery)
for the ordering policies and the compatibility limits on unevaluated
results and constexpr exceptions.

## Domain transformation diagnostic boundary

On baseline `a792f81d6ce04e8d4ee258730498bd2bd9e7dd53`, both compilers
diagnosed case 13 inside the library while computing the exception
specification for a fallback step on `int`. P14/P15 now establish the
viability of the completion and start chains before computing their library
exception specifications. Each step selects the customization by expression
well-formedness. An absent, deleted, or constrained-out customization can
fall back. A selected customization that produces an invalid result ends
the chain without retrying the default.

N5050 [exec.snd.transform]/3–5 defines selection, recursion and the
exception specification from the final expression. The clause gives no
general sender-result mandate or semantic requirement for every intermediate.
In case 13 the selected `int` leaves no viable next call, and a `void`
result cannot serve as a next call argument. Baseline `b77a61f` also
checked each intermediate against `sender`, excluding otherwise valid
custom chains. The current plan allows a non-sender argument when the
next custom call accepts it. The default transform, tag lookup, and
indeterminate transform retain their sender constraints. A scalar can
terminate a chain at a custom fixed point. The compatibility mandate in
[exec.domain.indeterminate]/2 still diagnoses a mismatched domain.
[Pinned N5050 execution wording](https://github.com/cplusplus/draft/blob/8ab1a9b574d97fea3809a2885c7f41f5d60b93f6/source/exec.tex)

A direct invalid call diagnoses the unavailable overload. In a dependent
probe, an invalid chain makes the transformation unavailable and routes
explicit-environment signature discovery through its existing profile
failure path. Genuine empty signatures remain valid. Environment-free
discovery and exception-only dependency retain their profile policies.
A user's unconstrained deduced-return body or invalid dependent
`noexcept` can still require a diagnostic when instantiated. The
immediate-context rules exclude separately instantiated constructs and
leave exception specifications outside the deduction substitution loci.
[Pinned N5050 deduction wording](https://github.com/cplusplus/draft/blob/8ab1a9b574d97fea3809a2885c7f41f5d60b93f6/source/templates.tex)
· [Pinned N5050 exception specification wording](https://github.com/cplusplus/draft/blob/8ab1a9b574d97fea3809a2885c7f41f5d60b93f6/source/exceptions.tex)

The fixed-point comparison ignores cv-qualification of expression types
and preserves the selected result category. Completion-domain lookup
follows each changed source type and the start domain follows the receiver
environment throughout. A repeated domain, source type, and source category
within one phase makes the chain unavailable. Terminating chains have no
library step limit.

Evaluation uses the discovered calls from both phases, including both
fixed points. A type-only plan records each domain and tag in reverse
order and emits one full expression for up to 255 calls. Padding passes
only the original reference through identity calls. The plan constructs
domains directly in their postfix
expressions, outermost first. This also keeps temporaries created by
default arguments of domain constructors alive. Within the block a class
prvalue directly initializes a by-value parameter, including a const or
immovable intermediate. A reference keeps its category. Exception
specifications include destruction and construction as well as invocation.

At 256 calls the evaluator falls back to groups of up to 32 calls. It prefers a
reference boundary, then the last usable forwarding boundary. The outer
call runs before the forwarding argument is destroyed. For an outer
domain that can be stored, a comma fold constructs the temporary and
binds it to the corresponding step before evaluating the inner calls.
The fold and evaluation share a full-expression. This keeps temporaries
bound to constructor default arguments alive through the final call,
including cleanup on exceptions. A 36-call installed regression counts
these guards independently of parameter destruction.

An explicit object parameter that needs a prvalue can defer its domain
construction. Overloaded explicit object calls can still move a stored
domain. The guarantee for stored domains does not extend to an object
returned by a separate producer or to defaults of calls inside it.

**Open differences from the literal expression**

* Forwarding a class prvalue as an xvalue can add a move. In the installed
  consumer, 256 calls introduce seven moves on GCC and Clang.
* If forwarding would reject every possible split or make a nonthrowing
  call potentially throwing, the inner block returns a prvalue. This keeps
  direct initialization but ends a full-expression. Parameters or hidden
  default arguments in that block can expire before the next block.
  A view into one of them can dangle. Do not rely on such a borrow.

For example, consider an immovable `stage<I>` and the following two
expressions. Each call to `make` takes a defaulted `const guard& = {}`.
The guard counts live instances. The consumer reads the counter.

```cpp
observe(make());                   // The guard is alive during observe.
observe([] { return make(); }()); // The guard has already been destroyed.
```

A forwarding reference instead materializes the stage and requires a
deleted move when passed by value. Neither an ordinary function return
nor a forwarding frame can reproduce both properties here. A C++23 fold
expands operators, whereas these customizations are arbitrary named
member calls. This counterexample rules out the tested decompositions.
It does not establish impossibility for every portable implementation.

`flow.execution.domains` checks domain-owned borrows, const immovable
results, constructor and function default arguments, exception behavior
and receiver teardown. `flow.execution.domain-transform` covers discovery,
diagnostics and chain lengths up to 64 steps. The separate
[installed expression suite](../../tests/execution-v2/domain-expressions/)
compares full event traces against literal calls compiled with the same
compiler and flags. The 35, 36 and 67 call controls now match. The
[35-call case](../../tests/execution-v2/domain-expressions/tests/public-calls35.cpp)
checks zero intermediate moves and 33 live default arguments independently
of the exception specification of the move constructor. At 256 calls
the separate literal oracle still finds 30 live guards instead of 254
for a potentially throwing move.
The [portable literal comparisons](../../tests/execution-v2/domain-expressions/#portable-literal-comparisons)
also check the returned move count, the lifetime of a default argument
at start and the exception specification independently.

[Internal N5050 wording draft](n5050-domain-transform-wording.md)

The following table and counts record the diagnostic repair through
`b77a61f`.

| Linux toolchain | Portable C++23 | Portable C++26 | Strict C++26 | Clang-compat C++26 |
| --- | --- | --- | --- | --- |
| GCC 16.2.1 / libstdc++ | Pass | Pass | Pass | N/A · requires Clang/libc++ |
| Clang 23.1.7 / libc++ | Pass | Pass | N/A · strict capability probe fails | Pass |

Each passing cell covers the differential probes against source headers and
an installed package consumed through `find_package`. Case 13 and the
combined P14/P15 dependent probes failed on the baseline and passed on the
candidate. Separate translation units retained the expected direct-call,
user-body, user-`noexcept` and indeterminate-mandate diagnostics. The full
GCC and Clang portable suites passed 94 tests each. The GCC strict and
Clang-compat suites passed 91 each, including installed consumers. The
portable suites exercised supported mixed-language use and profile
mismatch rejection. Other platforms and toolchains were not qualified
by this run.

## Awaitable discovery

**PARTIAL—LANGUAGE QUERY UNAVAILABLE.** The N5050 `[exec.awaitable]`
`GET-AWAITER` notation describes the transformations of an actual
`co_await` in context. C++26 supplies no demonstrated general portable
expression-level query for that operation.

For explicit awaits, [expr.await](https://timsong-cpp.github.io/cppwp/n5050/expr.await)
requires [member lookup](https://timsong-cpp.github.io/cppwp/n5050/class.member.lookup)
before falling back to the operand. Flow first tests the call on an
lvalue promise and preserves the operand category and call result.
If that fails, an unambiguous fallback member in a derived probe proves
absence of the name. An inaccessible, deleted, hidden or ambiguous
declaration blocks fallback. The resulting awaiter still has to satisfy
[exec.awaitable](https://timsong-cpp.github.io/cppwp/n5050/exec.awaitable).
Operator discovery uses the additional conversion probes below.
A callable data member satisfies the call probe. In native coroutine
controls GCC 16.2.1 rejected that form as a call to a non-function in both
C++23 and C++26. Clang 23.1.7 accepted it. Use a member function when
targeting both compilers.

For a final class, union or class with a virtual destructor an inheritance
probe is unsafe. A valid call still works. Otherwise all profiles reject
the unknown case, including a plain final promise accepted by native
`co_await`. Incomplete promises cannot establish absence. The qualified
modes supply no complete reflection lookup. Enumerating direct members
would miss inherited declarations. Only the owner of a complete promise
with no such name anywhere in its hierarchy may opt into identity fallback.
Specialize the constant before first use in every translation unit.

```cpp
#include <flow/execution.hpp>
struct plain_promise final {};
template<> inline constexpr bool
    flow::execution::promise_without_await_transform<plain_promise> = true;
```

This compile-time customization allocates nothing and has no runtime
lifetime or synchronization requirements. Flow's own discovery and
connection promises provide a callable transform. Code that relied on
identity after a failed transform call must supply a valid transform or
remove the conflicting declaration.

| Domain | Result |
| --- | --- |
| Qualified direct awaiters and explicit member `as_awaitable` returning a direct awaiter | Discovery and native connection cover exact value, void and reference results, error and stopped completion, and suspension and frame lifetime. An environment-specific customization must work with both the discovery and concrete promises. |
| Both explicit-call probes succeed | On an unqualified xvalue Flow compares ADL with a forwarding overload. A sole addressable non-template rvalue member can win when that probe wins. For a const lvalue member the free candidate must match identity rank and the const lvalue fallback must rule out a by-value tie. Other mixed cases, including member templates, can still be unresolved. |
| One or both probes fail | Additional name and conversion probes reject tested deleted, inaccessible and ambiguous operators. A private operator in a final class can still escape detection. `sender_in` may accept such invalid operands, followed by a hard error in the connection coroutine. A better exact member can also resolve an otherwise ambiguous ADL overload set. |
| Lookup, category and promise context differ | Caller ordinary lookup can see an operator unavailable to discovery. A copied lvalue is awaited as an xvalue. Customization can observe different promise environment return categories. Public connection and the direct sender fallback in `with_awaitable_senders` reject a predicted mismatch with the advertised inferred value signature. This check uses the same limited awaiter probes. |
| Sole non-viable member or non-member operator on an xvalue | The native rules use the operand itself. GCC 14.2 and 16.2.1 reject the tested lvalue-only operators. Clang 19.1.7 and 23.1.7 accept those cases. |

The coroutine regression tests check unequal native winner types,
explicit customization and sender adaptation, plus valid and invalid
native expressions in isolated compile checks. The compile checks
assert the native rules without making discovery false positives part
of the library contract.

## Subsequent corrections and open wording

P3826R5 and the Croydon execution changes are incorporated in N5050.
The June Brno wording delta was checked against `n5054`
(`45b03900ecb77e8964ba0c8e5ae1063387c2b7de`). The editor identifies N5054
as the C++29 working draft. Brno applied P4258R0 to that working draft.
Its two execution corrections are covered here. The other changes in
`exec.tex` between these pins fix the two-argument `let-env`, use the
receiver environment in the `when_all` example, supply the missing
`set_value` transform argument for `stopped_as_optional`, and remove
unrelated exception text from the run-loop scheduler identity requirement.
[Croydon report](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2026/n5047.html) · [Brno report](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2026/n5055.html) · [Brno motions](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2026/p4258r0.html)

| Brno correction | Requirement | Evidence |
| --- | --- | --- |
| [LWG 4359](https://cplusplus.github.io/LWG/issue4359) | A promise supplied to `as_awaitable` must be an lvalue. | `flow.execution.coroutine` checks that an lvalue is accepted and a prvalue is rejected. The implementation uses a promise lvalue parameter. |
| [LWG 4568](https://cplusplus.github.io/LWG/issue4568) | Query the spawned child in `env<>` so dependent children can bind their environment. | `flow.execution.scope` checks a child that needs a query, rejects it in isolation, supplies the query to `spawn_future` and verifies the result and join. |

| Item | Scope | Disposition |
| --- | --- | --- |
| [LWG 4657](https://cplusplus.github.io/LWG/issue4657) | Completion scheduler fallback and schedule-sender attributes | Open (New, no proposed resolution text in the issue at verification). First-party deviations from N5050 `[exec.get.compl.sched]/5.2` and `[exec.get.compl.domain]/2.4` omit implicit fallback for the channels documented below. Third-party fallback follows both clauses. Revisit this policy after WG21 resolves the issue. |
| [LWG 4658](https://cplusplus.github.io/LWG/issue4658) | Start scheduler forwarded to the schedule receiver in `continues_on` | Open. A downstream start-scheduler property need not identify the agent that starts the target schedule operation. |
| [LWG 4659](https://cplusplus.github.io/LWG/issue4659) | Inline attributes delegate to current scheduler | Open. Inline value metadata retains N5050 `get_scheduler` delegation. |
| N5050 `[exec.run.loop.types]` | Conditional stopped signature and stopped scheduler attribute | The named loop advertises the stopped scheduler without an environment. For a supplied stoppable environment it supplies stopped scheduler and domain queries. With an unstoppable environment stopped is absent, and the zero-argument member fallback is suppressed on both sides. |
| N5050 `[exec.run.loop.types]/6, /10.2` | Stop lookup on the receiver itself versus its environment | The signature rule uses `stop_token_of_t<E>`. The execution example calls `get_stop_token(REC(o))`. The project calls `get_stop_token(get_env(REC(o)))` so receivers that publish stop through their environment get the behavior described by their signatures. |
| N5050 `[exec.sync.wait]` and `[exec.sync.wait.var]` | Domain lookup on a sender with empty attributes | The pinned dispatch expression refers directly to the result type of a completion-domain query. For `get_completion_domain<set_value_t>(get_env(just(42)), wait_environment{})`, the query is unavailable. The project selects `default_domain` when the query expression is unavailable. This is a documented extension for ordinary unattributed senders, including `just` and third-party leaves. When the query is available, both CPOs dispatch the original sender using its domain type and the wait environment. `flow.execution.algorithms` checks both domain overrides, environment-aware precedence, wrong result types, absent queries, stopped and multiple value alternatives. |
| N5050 `[exec.sync.wait.var]/1–4` | Variant result wording | The alias applied to `decltype(into_variant(sndr))` in the literal wording introduces an extra variant and tuple layer. This implementation computes the result from the original sender alternatives, matching the result description in paragraph 4. Tests check the actual tuple alternatives. An accepted wording resolution was not identified. |
| N5050 `[exec.sync.wait]/5`, `[exec.sync.wait.var]/2` | Mandates versus constraints | The selected wait overload diagnoses invalid results. Installed probes CONTROL, NO_VALUE, MULTIPLE, BAD_RESULT and BAD_VARIANT check success and the specific mandate diagnostics. The algorithms test exercises both valid overrides. |
| N5050 `[exec.when.all]/2` | Zero children | Both adaptors reject an empty pack. The fan-in test checks both negative expressions and the replacement empty success via `just()` with receiver destruction. |
| N5050 `[exec.bulk]/5, /9.1.1.3` | Empty chunk | The default action constructs the range [0, shape). The explicit range rule requires that each invocation have begin less than end. The project skips the call at zero. |
| N5050 `[exec.spawn.future]/12` | State destruction during early observer cancellation | The pinned wording calls destroy while the child can still run. The project retires the observer and retains child storage until its terminal signal. |
| N5050 `[exec.scope.concepts]/5.3.3` and `[exec.scope.counting]/7` | Completion signatures of `counting_scope::token::wrap` | Wrapping `run_loop::schedule()` in `env<>` adds stopped because the counting scope supplies a stoppable token. The project follows the counting-scope requirement to implement stop-when. |

### Completion placement by scheduler

`[exec.sched]/5–6` requires the zero-environment value query to compare
equal to the source scheduler when available. It also requires paired
availability and type for both queries with the same tag and argument pack,
and scheduler equality when the scheduler query is available. The placement
and channel constraints in `[exec.get.compl.sched]/6–7` and
`[exec.get.compl.domain]/3–4` apply independently. Query argument packs
can have several environments. Signature discovery uses at most one.

| Scheduler or entry point | Supported metadata |
| --- | --- |
| Parallel | Value scheduler and parallel domain, including the void-domain alias. Errors and stopped may be delivered on the submitter. Replacement and default pool follow the same query policy. |
| Hosted CPU task and vector, including runtime CPU handles passed through `as_scheduler` | Value scheduler. The implicit default domain is available for value with a nonempty pack. Error and stopped can be inline. |
| Runtime I/O `schedule`, `schedule_at`, `schedule_after` | Same policy as hosted CPU task and vector. Raw CPU and I/O `enqueue(handle)` expose no placement. |
| Named loop | Value and conditional stopped as described above. Query packs with more than one environment expose stopped only if every supplied token type permits stop. Invalid token queries do not establish placement for stopped. |
| Hosted loop and native loop `enqueue` bridge | Value and stopped on the loop driver. The declared but unreachable error has no placement metadata. |
| Inline | Value follows N5050 inline attributes and the value fallback. Error and stopped are absent. |
| Task | Value scheduler and task domain. Stopped can be inline for an erased model. Error is absent from schedule signatures. Bulk can have errors and stopped without uniform placement. |
| Manual immediate and timers | Value on the addressed context's driver. Closed stopped and relative overflow error can be inline. |
| Signal slot | Value on the synchronous credit protocol. `schedule` is value-only. Bounded `try_schedule` also declares `would_block`, with no error placement. |
| Unstoppable affine scheduler wrapper | Value queries can delegate through the never-stop environment. Error and stopped placement are omitted. |
| `any_scheduler` | The erased schedule and handle expose no implicit completion placement. The current scheduler can be provided independently by an explicit receiver-environment property. |

Exposition-only names such as `receiver-of`, `sender-to`, `type-list`,
`queryable`, and `single-sender` describe internal constraints and behavior.


## Terminal routes and extension checks

The following are Flow extensions outside the N5050 inventory.

| Facility | Installed entry point | Contract test |
| --- | --- | --- |
| `select_t`, `select<I...>` | `<flow/execution.hpp>` | `select-routing` covers forwarding, discovery and inverse routes |
| `enable_passive_domain<D>` | `<flow/execution.hpp>` | `retarget` checks inherited domains, explicit final opt-in and active overloads |
| `dispatch_on_vector` | `<flow/execution/hosted.hpp>` | `vector-dispatch` checks discovery and admission. Its hardware case and `probe-pair.hardware` require qualified VES |
| `FLOW_UNDECLARED_COMPLETION` diagnostic | Flow child handlers | `completion-positive` and six `undeclared-*` control/rejection pairs |
| `register_probe_pair` | `<flow/execution/hosted.hpp>` | `probe-pair` checks CPU parity, dispatch and pool identity |
| Cleanup placement | `<flow/execution/extensions.hpp>` | `cleanup-routing` checks child start, terminal delivery and conflict handling |

The `exceptional-lifetime`, `erased-failure` and `future-cancellation`
contracts cover unwinding, isolated allocation failure and observer stop.

The private `detail/execution/effects.hpp` machinery groups declared
signatures by terminal route. Immediate senders complete at start.
`then`, `upon_error` and `upon_stopped` run on the selected predecessor
channel, including conversion of callback exceptions to errors. Unselected
channels retain their source. `continues_on` separates packet replay on
schedule value from direct schedule error and stop. A capture exception
travels in the packet. Child discovery and runtime forwarding use the same
projected environment. Each emission checks its channel and forwarding
categories. The table cannot infer arbitrary user code or prove an agent's
identity. Existing query and domain constraints still apply, including
the conservative N5050 fallback deviations for inline rejection.

`flow.execution.contract.routes` checks 216 combinations across `then`,
`upon_error` and `upon_stopped`. Each runs three channels, four paths
(direct, queued, target error and target stop), three receiver tokens and
two callback exception specifications. Checks cover token identity, callback
selection, terminal count, result and thread. Separate cases cover references,
throwing capture and the last child of `when_all`. The installed consumer also checks
diagnostics and substitution failure independently. The portable profile
uses type-based discovery in both language modes.

The extension header adds [async semaphore and permits](semaphore.md)
outside the standard synopsis. `flow.execution.contract.semaphore` checks
registration, ownership, competing grants and bounded callback depth within
and across semaphores. `flow.execution.contract.handoff` checks [single
allocation, caller storage and envelope lifetime](handoff.md).

## Remaining native dependencies

| Surface | Disposition and reproducer |
| --- | --- |
| Native hosted and managed scheduling, wait assistance and replacement backend | The bindings reuse the C++23 worker fabric and run-loop queue. The bounded portable host pool can assist nested waits using its existing worker. The assistance used by the default parallel backend is exercised by `flow.execution.parallel-backend.nested*`, with the exact native symbols wrapped for fault injection. |
| Files, sockets and runtime | Private resource contracts opt into `enable_sender` and lower in the completion domain. The installed resources test checks consuming connection, absent native signature aliases, stop and exactly one terminal signal on invalid handles. Runtime transform and quiescence have compile checks. The provider continues to own I/O storage, submission and retirement. |
| Vector dispatch | The installed hosted-pool test checks typed registration rejection and dispatch discovery. Native kernel tests exercise supported hardware. |
| Queue, cleanup, time, handoff, split, STATIC and erasure | The installed extensions test covers scheduled push/pop, pre-stop, allocator forwarding, typed failure cleanup, timer advancement, replay, erasure, busy storage and short storage. Native state machines remain shared. The public counting scopes replace native nesting. Checked self-join remains a native facility. |
| Signal scheduling and transport | The optional signal consumer uses the exact receiver and checks credit exhaustion, rearm and rejection of arbitrary receivers. The compiled signal start remains native. Transport retains its resource contract. |

The extension header is a project binding outside the C++26 synopsis.
The native machinery also remains available to C++23 regression fixtures.
The legacy names in the historical API notes are not migration targets.

## Installed parity audit

The original Partial rows retain their historical numbers. The following
installed tests give each row a reproducible entry point. Run CTest in
the external contracts consumer with `-R '^flow[.]parity[.]EX-'`.
A passing case covers the stated observation. It does not settle a
language limitation or an unresolved wording issue in the row above.

| ID | Installed consumer observation |
| --- | --- |
| EX-028 | Scheduler allocator identity, failure and cancellation in task-scheduler-allocator |
| EX-036 | Value scheduler on a scheduled run-loop sender |
| EX-037 | Inline sender completion domain and dispatch |
| EX-039 | Indeterminate domain forwarding to default transform |
| EX-047 | Valid, empty, dependent and malformed sender metadata |
| EX-048 | Void tuple, empty alternatives, typed error and stopped |
| EX-050 | Consumer transform signatures, elision, unwind and lifetime. Also require P0-03 and external long traces |
| EX-052 | Environment-dependent cvref results and invalid customization |
| EX-053 | Exact receiver environment, noexcept, rejected receiver and lazy start |
| EX-069 | Nested let_value over an owned move-only argument |
| EX-070 | Typed let_error recovery |
| EX-071 | let_stopped recovery to a value |
| EX-075 | Ordered values, rejection of zero senders and multiple alternatives |
| EX-076 | Independent ordered variant choices |
| EX-081 | Discarded and observed spawn_future children followed by join |
| EX-082 | Value, stopped and thrown error through sync_wait |
| EX-083 | Both alternative result types through sync_wait_with_variant |
| EX-085 | Constant empty set, relay and invalid signatures |
| EX-088 | Queued FIFO delivery through finish and drain |
| EX-089 | Coroutine scenarios 0, 1, 2 and 8. Mixed operators also require P0-01 |
| EX-093 | Coroutine scenarios 4 and 5 for erased scheduling and bulk |
| EX-094 | Task ownership, stop, allocation, failure and unwind scenarios |
| EX-097 | Scope close race, associations, joiners and reentrant callbacks |
| EX-098 | Parallel partitions, exceptions and borrowed identity |
| EX-101 | Installed hosted pool, completion queries and nested waits |
| EX-102 | Managed submission, identities, typed errors and shutdown. Requires the optional execution_runtime component |

The audit uses N5050 [expr.await](https://timsong-cpp.github.io/cppwp/n5050/expr.await),
[exec.awaitable](https://timsong-cpp.github.io/cppwp/n5050/exec.awaitable)
and [exec.snd.transform](https://timsong-cpp.github.io/cppwp/n5050/exec.snd.transform)
with the issue dispositions above. The native oracle compares a real
coroutine with discovery. In parity-await.cpp the empty final type and
the final type with a private declaration both reject a direct call
probe. Identity fallback is valid only for the former. The existing
opt-in remains available. The long transform test compares move counts
and live reference-bound arguments, including throwing moves. These
controls report discrepancies as ordinary failing tests.

Run `bash .github/ci/sequence-parity.sh` locally for each of the 16
portable configurations. Set `FAMILY` to `gcc` or `clang`, `STANDARD` to
`23` or `26` and `SANITIZER` to `none`, `address`, `undefined` or `thread`.
Set `FLOW_UT_INCLUDE` to the verified Boost.UT include root and use a
separate `FLOW_REPORT_DIR` per configuration.

The relocated consumer's 75 required tests cover 56 parity rows, 14
generated domain lengths, native discovery, three flatten suites and
error scheduler placement. CTest also runs the other regressions and
lengths 130 and 131. The separate domain suite covers 254 through 258.
A passing name does not override a failing extended control. The error
scheduler query selects a channel in a receiver environment. The two
error payload types share that channel.

Sequence metadata, ACK retirement and bounded resource policies are Flow
extensions. They do not form part of the standard execution audit.

### Experimental signature scheduler attributes

The [let environment](https://timsong-cpp.github.io/cppwp/n5050/exec.let)
uses a channel query. The existing channel scheduler always wins.
Flow additionally accepts a sender attribute such as

```cpp
auto query(flow::execution::signature_scheduler_t<
               flow::execution::set_error_t(long)>) const noexcept {
  return long_error_scheduler;
}
```

Use `signature_scheduler_t<Tag(std::decay_t<A>...)>` for the resolved
scheduler of a completion. The stopped key is `signature_scheduler_t<set_stopped_t()>`.
The query with the forwarded environment takes precedence over the form
without an environment. Only publish a key when every matching path uses
that resource. During connect, `let_value`, `let_error` and `let_stopped`
copy each distinct applicable scheduler once before moving the source.
The operation owns the snapshots. Keep the underlying resources alive
through completion. Queries must be safe for concurrent readers and for
keys that are never selected. Flow adds no allocation or wait for lookup.
A usable result is a scheduler with nonthrowing acquisition, copy and move.
Without a usable key the ordinary completion-domain and empty fallbacks
remain in effect. Reading a scheduler does not move work between threads.

#### Scheduler provenance in a nested let sender

Flow uses the same decision for signature discovery, exception analysis,
connection and delivery. A channel scheduler takes priority over an exact
key. If both are missing, a collision or a dynamic replacement with no
proven site hides only the parent's
`get_start_scheduler`. The query is absent in a `requires` expression.
A nested sender requiring it then fails `sender_in`. A local `write_env`
property can supply it explicitly. Completion domains, `get_scheduler`,
`get_delegation_scheduler`, allocators, stop tokens and custom forwarding
queries retain their normal precedence. A missing or unsuitable query
alone leaves inheritance intact, including for synchronous `just`.

- **Transformations.** For `then`, `upon_error` and `upon_stopped`, first
  determine the outputs of each input using its original argument
  categories. Include unchanged completions and every possible mapper
  exception. Group matching inputs by decayed signature. Follow a unique
  key recursively. Several keys require proof of a shared resource, such
  as a common incoming channel scheduler. Follow the keys together through
  projections and earlier transformations until they resolve to one query
  on the same object. Equal scheduler types or equal runtime values cannot
  establish that proof. When usable sender categories disagree on the
  input signatures, mapping, packing and replacement block implicit
  inheritance unless a channel scheduler already covers the output.
- **Projections.** `select` groups all source keys that project to each
  decayed output key, including empty success. A proof for the complete
  group does not certify arbitrary subsets. A transparent adapter must
  project the same environment for scheduler queries and conflict detection.
  `write_env` projects its local properties. A `let_*` with an unreachable
  selected channel forwards both kinds of evidence without invoking
  the handler.
- **Packing.** `into_variant` groups all value alternatives. For
  `stopped_as_optional` both a value and a stop can construct the same
  optional. Include the input of each potentially throwing construction
  in the routes for `set_error_t(std::exception_ptr)`. A preexisting
  collision survives even when there is only one matching input key.
- **Replacement.** Flow inspects types without invoking the factory.
  A setup failure runs on the input resource. Unselected completions
  retain their input key. After domain transformation, plain `just`,
  `just_error`, `just_stopped` and `read_env` also complete there.
  The proof crosses unchanged `then`, `upon_error`, `upon_stopped`,
  `select`, `into_variant`, `stopped_as_optional` and `write_env` expressions. Each
  child is checked after domain transformation in its projected environment.
  Other replacements can migrate. An output reachable through any such
  replacement blocks implicit start scheduler inheritance, even with a
  single input and output type. An explicit subsequent transfer can
  establish a new common resource.
- **Transfer.** `continues_on` starts a new analysis at the destination.
  The schedule value site replays captured packets, including capture
  exceptions. Direct errors and stops use their own explicit schedule
  routes. Overlap with replay is ambiguous unless the resource guarantees
  a common site, as `run_loop` does for stopped delivery.
- **Stop conversion.** `stopped_as_error` uses the same factory for its
  route table and its lowering to `let_stopped`. A converted error follows
  the stop site unless another path can emit the same signature.
  An unrecognized domain rewrite of the lowering blocks inference.
- **Bulk.** For the default indexed, chunked and unchunked loops, a value
  stays on its input site. The callback can add an exception at that site.
  Domain-selected backends keep existing channel guarantees. The default
  loop cannot prove additional routes for a different backend.
  Parallel and task bulk read the downstream environment through the
  initialized receiver while connecting the child. They borrow the
  receiver for the lifetime of the operation and do not cache its environment.
- **Launch.** `starts_on` uses the launch resource for a proven inline
  child. An independently scheduled child supplies its own resource.
  Packing outside the launch can retain a common child channel or a
  shared route established by the child in its launch environment.
  For example, `into_variant(starts_on(a, continues_on(s, b)))` keeps
  the value site of `b`. For `stopped_as_optional`, a stop on the first
  hop can compete with delivery on `b`. The two scheduler instances
  having the same type does not establish a shared route.
  A disjoint launch failure uses the first hop's own guarantee. The
  operation copies a delegated scheduler while its owner is alive.
  A launch failure that overlaps a child outcome, a potentially throwing
  scheduler snapshot or an opaque migration blocks implicit inheritance.
- **Public completion scheduler.** With a receiver environment,
  `get_completion_scheduler<Tag>(get_env(s), env)` can report a launch
  route only for a nonempty channel with one proven site across all its
  signatures. One exact signature does not establish a common channel.
  `starts_on(a, starts_on(b, just(7)))` reports the inner resource for
  values. A later `continues_on` can establish a different destination.
  The untagged launch query selects `default_domain`. A tagged value query
  can still identify the delivery domain. The receiver's start domain sees
  the lowered operation in its own environment at each level.
  Packing combines the child routes, including a stop converted to an
  empty optional. If a launch can also stop elsewhere, the combined
  value channel has no public scheduler.
- **Internal route evidence.** Packing first checks for a usable public
  query. If it is absent, a single exact signature or a nonthrowing
  `shared_scheduler` query for the entire inverse image can supply an
  owned scheduler. A group-only answer cannot be split into individual
  answers. Conflicting, partial or throwing group evidence is insufficient.
  A launch checks its child in the projected environment. A user start
  domain can replace an inner launch with inline work on the outer resource
  or migrate it to an unknown destination. Packing selects its dispatch
  domain using the original forwarding rules, before scheduler discovery.
  It checks both the completion and start transformations of the wrapper
  and child across usable cv/ref categories. A custom rewrite can change
  the resource even when the resulting sender type stays the same.
  Only recognized Flow transformations support reuse of the stored route.
  Discovery does not start work or invoke a dynamic factory.
- **Fan-in.** In `when_all` and `when_all_with_variant` the last arrival
  can belong to a child, the startup frame or an external cancellation
  callback. Only all-inline children with an unstoppable parent permit
  inheritance. A following `continues_on` can establish a known destination.
- **Other senders.** `on` retains its existing channel rules. Flow makes no
  additional per-signature inference through it. A custom sender can
  provide a channel or an exact key.
  Opaque adapters do not automatically forward the internal conflict
  marker. If usable sender categories disagree on completion signatures,
  shared attributes cannot establish an exact inverse mapping.

Rebuild consumers of the changed templates. The ordinary scheduler query
rules and the portable profile's discovery limits remain unchanged.

The standalone `tests/execution-v2/routing` consumer exercises this
extension and `transfer_operation` against a relocated installation.
Run `bash .github/ci/execution-routing.sh` with `FAMILY=gcc` or `clang`,
`STANDARD=23` or `26`, and `SANITIZER=none`, `address`, `undefined` or
`thread`. Set `FLOW_UT_INCLUDE` to the verified include root of
[Boost.UT](https://github.com/boost-ext/ut/tree/f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c)
(Boost Software License 1.0) and `FLOW_REPORT_DIR` to a separate directory
per configuration. Each run writes all fourteen contract results to `result.xml`.


The project follows [N5050 sender requirements](https://timsong-cpp.github.io/cppwp/n5050/exec.snd.general)
and [completion scheduler requirements](https://timsong-cpp.github.io/cppwp/n5050/exec.get.compl.sched).
Paragraph 4 of the former conditions the default answer on establishing a
common scheduler. Paragraph 5 constrains custom algorithm signatures.
Paragraph 7 of the latter ties an advertised scheduler to the delivering
resource. The [current sender text](https://eel.is/c++draft/exec.snd.general)
and [current query text](https://eel.is/c++draft/exec.get.compl.sched)
retain these distinctions. Flow additionally rejects unproven same-type
retargets through its exact and grouped route APIs.
