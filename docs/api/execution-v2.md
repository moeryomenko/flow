# First-party execution

Enable the component with `-DFLOW_ENABLE_EXECUTION=ON`, then install
the package. The default portable profile requires C++23 and exports
`cxx_std_23`. It uses the same discovery and tag rules for every translation
unit, including consumers compiled as C++26. Runtime exceptions and RTTI
are required. Execution currently also requires the compiler's
`__builtin_structured_binding_size` and the C++23 constant-evaluation
queries exercised by its configure probe. The tested compilers are GCC 16.2.1
and Clang 23.1.7; these are the lowest versions qualified by this
verification, not a C++23 language requirement. Other versions must pass the
expression probe. Debian GCC 14.2.0-19 failed the existing core query probe
and lacks `__builtin_structured_binding_size`; it is not supported by this
configuration. These are compiler capabilities, separate from the C++23
language requirement. The C++26 execution-clause inventory remains partial.

Select `-DFLOW_EXECUTION_PROFILE=strict` for the C++26 profile with
constant-evaluated exception handling, structured binding packs and pack
indexing. The configure probe tests those expressions on the selected
compiler and standard library. Select `clang-compat` for the existing C++26
Clang/libc++ type-based discovery and pack profile. The target exports its
profile selection to consumers without raising their language mode. Consumers
of either C++26 profile must explicitly select C++26; a lower mode is
diagnosed. Rebuild the library and all consumers when changing profiles.

### Profile selection and plugin lifetime

Every linked translation unit that includes the execution protocol contributes
a startup check, including inline-only users. Keep the profile probe macro
private to configure checks. CMake checks profile agreement within its target
graph. Under normal static linking rules a wrong archive leaves an unresolved
profile guard, and extracting two different guards produces a duplicate
strong anchor. Unused archive members need never enter the link.

The first valid registration selects one profile per loaded registry instance
(portable 1, clang-compat 2, strict 3). Concurrent claims have one winner.
The internal C entry point returns zero for that profile and one for any
other or invalid ID. Invalid IDs cannot claim the selector. A relaxed atomic
read suffices after selection because the ID never changes and publishes no
other state. It says nothing about readiness of a scheduler or plugin.

On Linux, configuration requires linker support for `-z nodelete`. Only the
shared registry receives this flag. On ELF loaders honoring `DF_1_NODELETE`,
its selection survives closing the last plugin and reopening it or another
plugin in the same namespace using that registry. Even with `-Bsymbolic`,
loading a conflicting plugin aborts the process with
`Flow execution profiles are incompatible`. This includes sequential
loads. There is no recoverable negotiation or guarantee that the check runs
before arbitrary user initializers.

On Linux, `flow::execution` passes `-fno-gnu-unique` to GCC for the library
and its consumers. This keeps the inline wait-assist TLS from pinning
the plugin on glibc. A successful `dlclose` does not prove that an image
was unloaded. Before
closing a plugin, join its threads and destroy operations, senders, receivers,
callbacks and other references to its code. Registry retention does not keep
plugin code alive. On other platforms the guarantee lasts only while the
registry remains loaded. A host requiring a longer lifetime must retain it.

Deploy one matching registry. Independent copies and separate loader
namespaces can make independent selections. Use the same profile everywhere
and never transfer C++ objects across incompatible boundaries. Matching IDs
or SONAMEs cannot establish ODR or ABI compatibility across header revisions,
compilers, standard libraries or ABI flags. A mismatch diagnostic cannot
undo effects of incompatible definitions.

The execution target now depends on a first-party shared registry even when
the execution backend is static. Deploy the registry with the application
and make it available to the platform dynamic loader. This is an ABI and
packaging change for consumers that previously deployed only static archives.

The guard makes inclusion of the execution protocol require a link to
`flow::execution`, even when the translation unit uses only inline
facilities. A successful guard does not allocate. The profile symbols and
operation-state implementation change the binary interface, so rebuild all
components and consumers together. Execution ABI stability is not promised.

```cmake
find_package(flow CONFIG REQUIRED COMPONENTS execution)
target_link_libraries(app PRIVATE flow::execution)
```

Include `<flow/execution.hpp>`. All algorithms and synchronous consumers
are in `flow::execution`. The library maps the two standard `std::this_thread`
wait CPOs into this namespace. Standard execution policy objects retain their
identity. Use the same namespace for customizations and pipelines. Similar
contracts do not imply type identity or bidirectional interoperability with
`std::execution`; Flow CPOs and sender types are distinct.

The [clause inventory](execution-v2-inventory.md) records the WG21 N5050
baseline, namespace mapping, test coverage, and open wording. The installed feature
manifest identifies the available facilities under `execution`.

## Contract comparison

The project tracks [WG21 N5050](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2026/n5050.pdf).
Compare later wording separately in [exec.getcomplsigs](https://eel.is/c++draft/exec.getcomplsigs),
[exec.snd](https://eel.is/c++draft/exec.snd), and
[exec.recv](https://eel.is/c++draft/exec.recv).

| Area | C++23 portable | C++26 project profiles | N5050 standard library |
| --- | --- | --- | --- |
| Discovery | Uses typed internal dependent and unavailable results. A sender whose dependency is expressed only as a constexpr throw cannot report that dependency here. | `strict` retains the exception-based dependent and invalid diagnostics. `clang-compat` uses typed discovery. | Completion-signature discovery specifies standard completion types and a dependent-sender exception path. |
| Sender tags | Portable decomposition supports qualified aggregates with 2–16 bindings and the tuple-like cases described below. | Strict and compatibility profiles use structured binding packs and pack indexing. | The standard defines its own sender and expression requirements; it does not expose the project implementation. |
| Type identity | The same portable profile shares project types across C++23 and C++26 translation units built with an ABI-compatible toolchain. | Different project profiles must not be mixed. | Standard CPOs and sender/receiver types are distinct from the project types. |
| Interoperation | Source-level resemblance does not establish that a standard receiver can consume a project sender. | The reverse direction likewise requires a separate implementation-specific test. | Availability and supported operations depend on the standard library; parallel execution policies do not demonstrate sender support. |

## Clang 23.1 with libc++

To build the opt-in compatibility profile, select libc++ for the producer
and every consumer of the installation.

```sh
cmake --preset clang -B build/clang-execution \
  -DCMAKE_CXX_FLAGS=-stdlib=libc++ \
  -DFLOW_ENABLE_EXECUTION=ON \
  -DFLOW_ENABLE_CLANG_EXECUTION_COMPAT=ON \
  -DFLOW_EXECUTION_PROFILE=clang-compat
cmake --build build/clang-execution
```

`FLOW_ENABLE_CLANG_EXECUTION_COMPAT=ON` retains the historical
`clang-compat` default on a fresh configuration. An explicit
`FLOW_EXECUTION_PROFILE` overrides that default. With libc++, policy
support is selected independently from discovery and its compile and link
options are carried by the exported target.
The feature manifest identifies this profile as `clang-compat` under
`execution.signature_discovery`. Use `sender_in` to check for usable
signatures and `dependent_sender` to check whether discovery requires an
environment. Keep the producer and consumer on the same profile.

## C++26 signature discovery

Return a constant `completion_signatures<...>` from a static customization.
If discovery needs an environment, provide only the one-environment overload.
A selected but invalid customization prevents fallback to another overload
or inferred awaitable signatures. Discovery with an environment transforms
the sender first. Discovery without one uses the original sender. When both
sets exist, the sender must cover the environment-specific signatures in
its environment-free set. Only error and stopped alternatives may differ.

A genuine `completion_signatures<>` is valid. An uncaught failure of
`get_completion_signatures` cannot initialize a constant in either C++26 profile.
In Clang compatibility mode, a failed call can still have a private marker
type in an unevaluated context. A transparent `auto` relay can forward the
query directly. Initializing a local `constexpr` variable from the failed
call or inspecting its deduced type is outside the portable contract.
Use `sender_in` before naming `completion_signatures_of_t`.

Strict discovery evaluates a rejected expression before raising its own
error. A customization's original exception can therefore be caught by
type, including a subclass of `dependent_sender_error`. The rejected public
expression has type `completion_signatures<>` in this profile. Clang
compatibility cannot execute that exception path or identify the cause of
failed constant evaluation. A sender that communicates dependency only by
throwing is unavailable in this mode. This limits N5050 conformance.

`when_all` discovers each child and checks its value count and decay
construction before proceeding to the next child. The first failure wins.
Flow checks callback validity across matching `let_*` alternatives
before querying nested senders in signature-list order. For `continues_on`,
it queries the source before the schedule sender. These last two ordering
choices are library policies.

The C++23 portable profile retains its earlier type-based behavior, even
in C++26 translation units. Failed queries can yield constant internal
markers. Mixed failures can be reduced across all children before validating
their signatures. As in Clang compatibility mode, a sender that signals
dependency only by throwing is unavailable. Use `sender_in` to test validity
in every profile.

Completion scheduler and domain query availability is identical across the
profiles for the same scheduler, tag and environment pack. The bounded
resource opt-out described below does not depend on signature-discovery
status. Check `sender_in<S, E>` separately before using a sender's completion
signatures; a callable signature-discovery CPO alone is insufficient.

## Senders, receivers and operations

Use `sender_tag`, `receiver_tag` and `operation_state_tag` as the base tags
for the corresponding nested concept aliases. A sender's
`get_completion_signatures<Self, Env...>()` is a static constant-evaluation
entry point. Supply zero or one environment type. With an environment, the
library transforms the sender before selecting the member. A dependent
sender in the strict profile can report a missing environment by throwing
`dependent_sender_error`.
`tag_of_t<S>` also reads the first binding of supported decomposable
senders. The portable aggregate implementation supports two through sixteen
bindings when the compiler supplies its structured-binding-size builtin.
Larger aggregates are not qualified in this profile. For tuple-like types in every profile,
every element must provide `std::tuple_element<I, T>::type` for unqualified
`T`, even when the sender is cv-qualified; cv-only element specializations
are not qualified. Member `get<I>` must be callable for every element.
ADL-only `get<I>` is supported when the class is non-final, non-polymorphic,
and has no member named `get`, including private or deleted members;
ambiguous cases, polymorphic and final ADL-only classes are not qualified. A member named `get` unrelated to structured binding can also
prevent the conservative ADL path. The strict and Clang compatibility profiles
retain their structured binding packs for aggregates; their tuple-like ADL
path has the same conservative restriction. Tag selection performs no sender work.

A receiver is movable without throwing. Provide each advertised completion
as a nonthrowing member callable on a non-const receiver rvalue. The final
class specifier prevents a receiver from modeling the receiver contract.
The operation may retain a receiver and any borrowed objects until terminal
entry. Keep those borrows valid through that point.

`connect(sender, receiver)` returns a typed operation in stable storage.
Connection can copy or move captures and can throw. The nonthrowing
`start(operation)` takes a non-const lvalue and starts it once. Destruction
before start releases the state without starting work. After start, keep the
operation alive until terminal entry. A terminal receiver may destroy the
operation. Move or copy any state-backed payload needed after that destruction
before releasing the operation.

## Environments and inline algorithms

`get_env` preserves borrowed environments. `env` looks up properties in
declaration order. `prop` stores its value and can refer to an existing
object through `std::ref` or `std::cref`. Keep a referenced object alive
through its last query. A missing stop query yields `never_stop_token`.
The profile accepts both native in-place and standard shared stop tokens.

`just`, `just_error` and `just_stopped` store their inputs for later
delivery. `read_env` runs its query during start. `write_env` places supplied
properties ahead of forwarding properties from the downstream receiver.
Completion queries on composed adaptors retain these overlays during
scheduler delegation. Attributes obtained from `write_env` can borrow the
stored overlay. Keep the sender alive while using those attributes.
`schedule_with_resource` adds resource and allocator queries to the
attributes and preserves the underlying placement policy.
When `with_memory_resource` joins attributes, a completion query uses
the environment projection of the member that supplies its result.
`unstoppable` supplies an unstoppable token and forwards other forwarding
queries. A receiver-supplied allocator can participate in constructing
operation captures during connection.

`then`, `upon_error` and `upon_stopped` call a function for one completion
channel and forward the remaining channels. A void result delivers empty
success. Reference results retain their category. A callback returning a
cv-qualified class prvalue such as `const T` advertises `set_value_t(const T&&)`.
This preserves the actual argument category and allows a downstream transfer
to account for a potentially throwing copy. A potentially throwing invocation
can deliver `std::exception_ptr`. `let_value`, `let_error` and `let_stopped` retain the
selected predecessor values, call the factory with lvalue arguments, and
start the returned sender. The nested sender can use those references until
its completion. A nested sender can change the completion scheduler and
domain. A recovery can add a success on the resource that delivered an
error or stopped. The adaptors expose placement queries only for channels
whose placement they can establish from their source and the queried
environment. Pipes can apply an adaptor or compose adaptor closures,
including consuming closure objects with move-only captures.

`into_variant` packages the possible value signatures as a variant of
tuples. `stopped_as_optional` converts successful values and stopped into
engaged and disengaged optional values. `stopped_as_error` delivers its
stored error on stopped. The synchronous wait expects one value alternative.
The variant wait can handle senders with several value alternatives. Both
waits return an optional, with a disengaged result for stopped, and
rethrow errors. A `std::error_code` becomes a `std::system_error`.

### Value projection (Flow extension)

Include `<flow/execution.hpp>` and link `flow::execution`.

```cpp
namespace ex = flow::execution;
auto reordered = ex::select<2, 0>(ex::just(10, 20, 30)); // 30, 10
auto second = ex::just(10, 20) | ex::select<1>();       // 20
auto empty = ex::just(10, 20) | ex::select<>();         // success, no arguments
```

`select<I...>` is a stateless adaptor with zero-based `std::size_t` indices.
Its closure composes with other adaptors. Domains see the common tag
`select_t` and data `std::index_sequence<I...>`. Each reachable value
signature must have all the requested positions and each position may
appear only once. An invalid projection fails `sender_in` in the environment
where the signatures become known. Error and stopped pass through unchanged.
An empty projection preserves the absence of a value channel.

The expression owns its captured child. Creation and connection retain the
conditional exception guarantees of their captures and child connection.
Delivery forwards selected arguments in order with their original cv/ref
categories. It leaves discarded arguments untouched and adds no allocation,
blocking, exception channel or thread switch. References still borrow the
original objects. Keep them alive through every use and synchronize access
as required by the source.

Equal output signatures merge. For each output Flow checks all contributing
input routes in the forwarded environment. A common route requires a single
proof covering those inputs. Distinct outputs can retain different exact
schedulers. A collision without proof hides an inherited start scheduler
from the corresponding `let_*` continuation. Querying attributes starts no
work. Keep the sender alive while using borrowed attributes.

## Execution contexts

`inline_scheduler` completes inline on the calling thread. `run_loop`
offers borrowing schedulers connected to one FIFO driver. Supply one driver,
keep the loop alive for all handles and operations, and stop starting new
work once the driver has returned. `finish()` may run before `run()`.
The driver drains already queued work and accepts work submitted by a
draining operation before retirement.

Run-loop schedule operations poll the receiver's token on the driver.
Unstoppable environments have only an empty success signature. Stoppable
environments also have a stopped signature and may query the driver for
stopped. The zero-environment stopped scheduler query is available as
specified for the named loop. With a supplied unstoppable environment,
stopped scheduler and domain queries are unavailable. The legacy hosted
loop advertises a driver for value and stopped because its bridge declares
both signatures. Its declared error alternative has no completion placement
query. The wait's local loop provides current, start and delegation schedulers.
Keep any other resources needed by the sender driven while waiting.

The inline scheduler's value query delegates through `get_scheduler` as in
N5050. An environment can name different current and start schedulers, so
this lookup can differ from the start resource. [LWG 4659](https://cplusplus.github.io/LWG/issue4659)
tracks that wording. The inline scheduler has only a value signature.

When a sender has no value completion-domain query, the synchronous wait
uses the default domain. The inventory records the wording question for
this case and the completion-scheduler query restriction for absent channels.

### Route proofs and domain transformations

A completion scheduler identifies a resource instance. Two run loops can
have identical scheduler types and distinct driver threads. With an
environment, Flow checks the value and start transformation steps before
reusing the stored destination of `continues_on`. An opaque rewrite can
replace that destination even when the final type is unchanged. An
unproven route blocks the ordinary, exact and grouped answers and prevents
a reachable `let_*` from falling back to an unrelated parent start scheduler.
A genuinely synchronous source can still inherit its parent. Without an
environment, a stored destination describes the original expression.

For nested forwarding adapters the environment used by a query can hold
references to temporary wrappers. At connection the wrappers are values.
Flow also checks the reconstructed projections for receivers that return
the environment by value, by mutable reference or by const reference.
A constrained transform in any of these paths can invalidate the answer.

Queries do not invoke the user transformation or a continuation to guess
a destination. The domain owner must uphold published channel and placement
contracts. A transformation that violates those contracts has no portable
delivery guarantee. Flow's defensive tests check the absence of a stale
answer separately from the observed delivery of the particular fixture.

For a non-final subclass of `default_domain`, the implementation checks
lookup through a second base path to the same inherited static member.
For a final class C++23 cannot use that test. Comparing the address of a
particular specialization misses competing overloads. A domain owner may
specialize the following variable template before the first use of the
domain, consistently in every translation unit.

```cpp
struct local_domain final : flow::execution::default_domain {};
template<>
inline constexpr bool
    flow::execution::enable_passive_domain<local_domain> = true;
```

This opt-in promises that **all** selected transforms are the inherited
default for every phase, sender category and environment. It has no runtime
state, allocation or synchronization. Leave the default `false` on active
domains. The promise does not cover custom sender-tag rewrites. Automatic
recognition of an arbitrary unannotated final domain remains unsupported.

### Undeclared child completions

When instantiating the actual completion handler of `then`, `upon_error`,
`upon_stopped`, `select` or `let_*`, Flow diagnoses an unadvertised delivery
with `FLOW_UNDECLARED_COMPLETION`. The child is checked after transformation
in the projected environment. The tag and arity must match and each
argument must have the declared forwarding category. A value and its
rvalue reference agree, while mutable and const lvalue references remain
distinct. This check adds no state or runtime branches. Ordinary receiver
compatibility and callback discovery are separate checks. A user sender
connected directly to a user receiver can invoke it outside these handlers.
Flow cannot observe such a call without changing the receiver seen by
the sender.

## Scheduling transitions and fan-in

`starts_on` starts the child on the supplied scheduler. `continues_on`
starts the child in its upstream environment, owns a copy or move of its
completion, and uses the supplied scheduler for delivery. A failure from
that scheduling operation takes precedence over the stored child result.
`schedule_from(sender)` is the unary sender boundary used by the transfer.
The transfer advertises value placement when the child can produce value
and the target supplies placement. Its stopped placement query is omitted
when a supported sender category cannot stop, or when the stopped routes
do not have a provably common placement. A captured stopped completion
uses the target's value placement when the target schedule cannot stop.
An inline scheduling rejection can
deliver stopped on the submitting agent, so a transfer to a parallel
scheduler has no stopped placement query. Error and stopped recovery
adaptors can combine resources. The nested sender receives a start
scheduler or a domain overlay only when the handled channel supplies that
placement information.

`on(scheduler, sender)` obtains the return resource from the receiver's
start-scheduler query. `on(sender, scheduler, closure)` obtains it from
the child's value completion scheduler in the supplied environment. The
closure operates on a sender that delivers on the target resource.

`when_all` starts all children and reports successful values in input
order. It requests sibling stop on error or stopped and waits for every
started child. Error takes precedence over stopped. A requesting thread
can synchronously complete children. A separate arrival bit keeps the
embedded stop source valid until that request returns, even if all children
signal during it. A token that is already stopped is forwarded to the
children, which decide whether to observe it. `when_all_with_variant`
packages each child's value alternatives before combining the children.

## Bulk execution and scopes

`bulk`, `bulk_chunked` and `bulk_unchunked` take a standard execution
policy, an integral shape and a copyable callable. The portable implementation
runs the callable on the agent that delivered the child value. `bulk`
transforms into `bulk_chunked` in the default domain. The default chunked
implementation invokes one nonempty range for positive shapes. The
unchunked form invokes one call per index. The callable receives lvalues
for the child arguments. A thrown invocation delivers `std::exception_ptr`.
Errors and stopped from the child pass through untouched.

`simple_counting_scope` provides a borrowing `token`, `close()` and
`join()`. A token can acquire a move-only association. `associate` acquires
one when creating the sender, and an associated operation holds it until
the operation is destroyed. Closing prevents later associations. A join
with no outstanding work completes inline. Deferred joins deliver through
the receiver's start scheduler once the final association retires. Keep the
scope alive through use of its tokens and associations. Destroying a used
scope before it joins invokes `std::terminate`.

`associate` wraps its input before asking the token for an association.
If either step throws, the exception propagates and already constructed
objects unwind. A refused association completes stopped on start. Copying
a copyable associated sender requests a separate association. A failed
copy releases that association and leaves the original usable.

`counting_scope` also provides `request_stop()`. Its token forwards scope
stop to the wrapped sender alongside the downstream stop token. An active
scope stop request keeps the join pending until callbacks finish accessing
the scope's stop source.

`spawn` eagerly starts eligible empty-success or stopped senders if their
scope accepts the association. `spawn_future` eagerly starts an eligible
sender and returns a consuming sender carrying the eventual result. The
future keeps its association through result consumption or abandonment.
Abandonment requests stop if the child is still running. A future observer
can complete stopped before a child that ignores cancellation retires.
The child keeps its operation storage and association through retirement.
Stopping one observer requests stop only for its child. A child can respond
synchronously inside the callback or complete later. Only the first
observer result is delivered. A throwing child connection unwinds before
start. A completed join alone cannot establish that all destructors have
returned.
Both forms use the allocator from the supplied environment or the wrapped
sender's attributes when present.

## Awaitables and tasks

`connect` accepts awaitables alongside member-connected senders. An awaitable
operation owns its suspended coroutine frame and starts it through `start`.
It can deliver the value produced by `await_resume`, empty success for void,
`std::exception_ptr`, or stopped. The member `connect` path still uses typed
operation states directly.

`as_awaitable` adapts a sender for a coroutine promise and honors
`get_await_completion_adaptor` on sender attributes. Use
`with_awaitable_senders<Promise>` when defining a promise that awaits senders
and propagates stopped to its continuation. A successful sender await yields
one value or a tuple for a multi-datum success. A sender error becomes an
exception. Stopped invokes the promise's `unhandled_stopped` hook.

Native `co_await` resolves member and non-member operators together in the
coroutine's lookup context. Flow uses separate explicit-call probes
and conversion ranking probes for automatic sender classification and
signature discovery. They resolve certain mixed xvalue calls with a
non-template member. Other calls can remain unresolved even when the
native expression has a unique winner. A failed probe can hide a deleted or
inaccessible winner or ambiguous lookup or overloads. As a result,
`sender_in` can succeed for an operand that causes a hard error when
`connect` instantiates the native await.

For mixed overloads, expose a direct awaiter through an explicit
`as_awaitable(Promise &)` member. The member selects the awaiter and retains
the state it needs until resumption or destruction. With an environment,
the fallback signatures include the exact `await_resume` result
(`set_value_t()` for void), `set_error_t(std::exception_ptr)`, and
`set_stopped_t()`. A customization that requires a promise can have
dependent signatures when queried without an environment. Keep the
advertised result and the result under the concrete connection promise
consistent, including reference category. The connection fallback awaits
the stored operand as an xvalue. A category-sensitive source can advertise
a different result when passed as an lvalue. With inferred signatures,
`connect` rejects a mismatch between the advertised value signature and
the result predicted under its concrete promise. The direct sender fallback
in `with_awaitable_senders` diagnoses the same mismatch. A standalone
signature query can still succeed because it has no concrete receiver.

An explicit sender can supply `sender_concept`, static
`get_completion_signatures`, and member `connect`. Static signatures take
priority over inference. `as_awaitable` honors a valid explicit member
customization first. With mixed operators and an explicit sender protocol,
Flow can adapt the sender in a `with_awaitable_senders` promise even
when the raw operand would have a valid native await. An ordinary `task`
await requires a sender.

Awaitable conformance is partial. GCC 14.2 and 16.2.1 rejected the tested
direct-await fallback with a sole non-viable ref-qualified member or
non-member operator. Clang 19.1.7 and 23.1.7 accepted those cases. See the
[clause inventory](execution-v2-inventory.md#awaitable-discovery) for the
scope of discovery and connection coverage.

`affine` restores completion to the receiver's start scheduler. The return
transfer suppresses token cancellation for the schedule operation itself.
The original sender still sees the receiver's stop token. An eligible
sender can provide an `affine()` member with equivalent placement.

`task<T, Environment>` is a consuming sender backed by a suspended
coroutine. Value results, thrown exceptions, typed `co_yield with_error{...}`
and stopped are delivered after its frame is destroyed. `Environment` can
select the allocator, start scheduler, stop source and error types. An
allocator argument to the coroutine function can supply frame storage.
An identical receiver token type is passed through. With a foreign token,
connection can allocate and register a callback using the task allocator.
The callback retains its source through a stop request, including requests
that retire the coroutine synchronously. A custom token with no default
constructor can supply its disengaged state via a source constructor that
accepts `nostopstate`.

`get_scheduler_allocator` (tag `get_scheduler_allocator_t`) is a forwarding,
nonthrowing query. It calls the const environment's query for this tag,
falling back to its `get_allocator` query only if the first is absent.
Both can be absent. A throwing or invalid dedicated query makes the call
ill-formed even when the ordinary allocator would work.

The result retains its reference category. On either path the allocator
must support allocation and deallocation with the cv-qualification of the
query result. For example, a property storing a `std::allocator<T>` returns
a const reference, which cannot allocate. Return that allocator by value
from a nonthrowing query, or use `std::ref` to borrow a mutable allocator.
The separate `get_allocator` query keeps its existing behavior.
The query adds no allocation, blocking or synchronization of its own.
Callers must keep referenced storage alive and synchronize shared use.

At start, a task takes a matching `start_scheduler_type` directly from
the receiver's `get_start_scheduler` query. Otherwise it tries construction
with the start scheduler and scheduler allocator, the scheduler alone,
the allocator alone, then neither. Both queries use the same receiver
environment. Their results must stay valid for the operation's lifetime.
If no constructor works, connection is unavailable. Scheduler construction
can allocate or block. An exception escaping it terminates the process
because start is `noexcept`. The coroutine's frame allocator is separate.

`task_scheduler` holds a shared scheduler handle and a typed schedule
implementation behind its interface. Connection prepares the operation
using the selected allocator. Starting it uses that prepared operation.
Its schedule sender supplies an in-place stop token to an underlying
schedule operation that accepts that environment and advertises stopped.
Value-only backends sample cancellation at delivery. The erased schedule
advertises value placement and its task domain. An admissible stop-aware
backend can complete stopped inline, so erased schedules omit stopped
placement even with a stoppable receiver. The task bulk domain
decay-copies the predecessor's values and dispatches chunked and unchunked
work through the underlying scheduler's bulk customization. Preparation
occurs after the predecessor's value completion and reports allocation
or connection failure through `set_error(std::exception_ptr)`.
A bulk sender carrying reference results can require an environment for
signature discovery when scheduler selection determines whether the values
are copied or forwarded. The task bulk domain requires copyable referred-to
values for lvalue results.

The erased scheduler uses copies of its constructor allocator for the
backend, typed schedule and bulk operations, and any shared foreign stop
source created for a schedule sender or task bulk proxy.
A stop-capable foreign token gets a source and callback during connection,
including when it already has a stop request. An in-place token, a
never-stop token, or a foreign token with `stop_possible() == false`
needs no adapter source.

Connection propagates allocation failure before start or completion. If task
bulk fails to allocate its typed operation after the predecessor delivers
value, it completes with `set_error(std::exception_ptr)`.
The operation deregisters its foreign callback before terminal delivery.
An in-flight stop callback retains the source until its request returns,
even when the receiver destroys the operation during the request.

Allocator copies accompany each allocation through deallocation. Keep any
external memory resource alive until the last deallocation, including releases
on completion or stop-request threads, and use a resource suitable for the
threads that access it. User schedulers, receivers, callables and token
implementations control their own allocations. The execution inventory tracks
the remaining qualification of [N5050 `exec.task.scheduler`].

## Parallel scheduler and replacement

`get_parallel_scheduler()` obtains a shared backend and returns a
`parallel_scheduler` with parallel forward progress. Scheduler equality
compares backend identity. Schedule operations keep the backend alive until
terminal entry and provide a nonthrowing receiver proxy with operation-owned
scratch storage. The first call creates the default hosted task pool. Its
worker count follows the calling thread's effective CPU affinity on Linux
and hardware concurrency elsewhere, with a range of 1 to 256 workers and
1,024 queue entries. Workers persist, are unpinned, and park when idle.
The execution target links the portable hosted resource. The pool is
retained for process lifetime, including static destruction. Wait for user
operations before destroying resources their callables or receivers use.

An accepted schedule delivers on a pool worker after the hosted slot and
permit have been returned. A request can acquire the internal publication
mutex under contention. It makes one reservation attempt and does not wait
for queue space. A full queue or a failure to allocate fallback scratch
reports `std::exception_ptr` inline. An already stopped request may stop
inline. Completion scheduler and domain queries for error and stopped are
unavailable for both the scheduler and its schedule-sender attributes, even
with receiver environments. Only successful value placement is guaranteed.
The hosted pool and runtime I/O adapters use the same conservative query
policy. This intentionally differs from N5050's implicit nonempty-pack
fallback while LWG 4657 remains open. The normal schedule fits in its
operation-owned scratch. One aligned allocation supplies fallback storage
when the provided span is too small.

The `flow::execution::sync_wait` drives its ordinary delegation scheduler.
Inside a default pool callback it also helps that pool on the current lane
and checks the local wait queue between assisted tasks. When neither can
make progress, the lane waits for a local post, terminal completion, or
a change in the pool. This wait relies on the default pool's private
callback-only descriptor with no timed admission. Synchronous nesting
consumes stack space. User-managed barriers, arbitrary dependency cycles,
and simultaneous start of every submitted operation have no progress
guarantee.

The `run_loop` layout and the private wait-assist interface changed.
Rebuild the library and all consumer translation units together.

For `par` and `par_unseq` bulk on this scheduler, the backend receives the
index space. The default backend uses bounded helper publication and
contiguous range claims. Unchunked execution still delivers singleton indices.
For `seq` and `unseq`, a nonempty shape uses one backend unit. Work already
in a chunked callable runs through its return. Stop is sampled between range
claims and singleton invocations. A final stop request racing completion can
produce either value or stopped. All callable invocations finish before the
terminal call, with captured callable errors taking precedence over stop.
Callables receive the same argument packet objects and are responsible for
synchronizing shared writes. Completion order and chunk size can vary.

Zero and negative shapes do not invoke the callable. In particular we keep
zero backend units for the empty `seq` and `unseq` index space where
[N5050 `exec.par.scheduler`]/11 specifies one. Nonnegative shapes wider than
the backend index space report `std::exception_ptr`. The portable adaptor
for borrowed lvalues preserves references and executes on predecessor
completion. That fallback bypasses the scheduler domain dispatch described
by /11–12. For bulk sources with completion attributes,
the signature answer without an environment keeps the error and stopped
alternatives that a supplied environment can enable.

[N5050 `exec.task.scheduler`]: https://timsong-cpp.github.io/cppwp/n5050/exec.task.scheduler
[N5050 `exec.par.scheduler`]: https://timsong-cpp.github.io/cppwp/n5050/exec.par.scheduler

The nested namespace `parallel_scheduler_replacement` exposes
`receiver_proxy`, `bulk_item_receiver_proxy`, `parallel_scheduler_backend`,
and `query_parallel_scheduler_backend()`. To replace the default in a
program using the static package, define that function in the program.
Return a `std::shared_ptr` to the backend and keep all scratch use and bulk
invocations before terminal entry. Receiver and scratch references are
borrowed through that entry. A custom backend must dispatch successful work
on its execution resource. `receiver_proxy::try_query` supports the
`get_stop_token` query with an `inplace_stop_token` result. A null backend
causes `get_parallel_scheduler()` to invoke `std::terminate`.

## Hosted resources

Request the `execution_hosted` component, link
`flow::execution_hosted`, and include
`<flow/execution/hosted.hpp>`. `enqueue(handle)` accepts the ordinary
legacy loop handle and the native task and vector handles. The returned
senders keep the native empty value alternative and the native typed
errors. Their operations submit once. Vector scheduling places a completion
on the vector route.

`as_scheduler` accepts the borrowing handle from the ordinary legacy loop.
It preserves resource identity and reports weakly parallel progress.
Successful values and observed stop run on its driver. The error signature
is `std::exception_ptr`, and the ordinary loop currently reaches only value
and stopped. Keep the loop and driver available through submitted work.

Pool enqueues publish on the task or vector route addressed by the handle.
An accepted operation completes on a worker. Pre-stop, a closed resource,
queue exhaustion, and a busy publication gate can complete inline. The
scheduler and its schedule sender report value placement only. The raw
handle overload of `enqueue` makes no placement claim. The native
stop polling points are preserved for default, in-place and shared tokens.

`manual_execution_context` owns its clock and ready queue. Its scheduler
borrows the context. Create timers with `schedule_at` or `schedule_after`,
advance with `advance_by` or `advance_to`, then drive ready work with
`run_one`, `run_some` or `run_until_idle`. The immediate and timed
senders advertise the context for value, which is delivered by the agent
driving that context. A closed context can deliver stopped inline, and an
overflowing relative deadline can deliver error inline. Close with
`finish` and drive all pending work before destruction. See
[hosted resources](hosted.md) for threading, timer overflow and ordering.

`fixed_thread_pool::get_vector_scheduler()` returns a `vector_scheduler`.
Use `register_kernel(scheduler, manifest)` and, on success,
`dispatch(scheduler, *kernel, bindings, options)`. Registration requires
the pinned vector configuration and supported ISA. The sender retains the
leases through dispatch and reports the [CPU errors](cpu.md) directly.
The separate task route returns a `task_pool_scheduler`.

The hosted Flow extension `register_probe_pair(ves, hops, rounds)` accepts
a `const vector_scheduler&` and two unsigned counts. It returns
`std::expected<flow::cpu::probe_pair, flow::cpu::kernel_error>` without
throwing. Use `pair->select(mode)` as the kernel argument to `dispatch`.
Registration forwards the [CPU contract](cpu.md#adaptive-probe-selection)
without starting a kernel, allocating a selector or changing the task
scheduler. Keep the pool alive through registration and all dispatches.

The attributes of `flow::execution::dispatch` report the supplied
`vector_scheduler` through `get_completion_scheduler<set_value_t>`, with or
without a receiver environment. The query copies the borrowing handle
without starting the kernel. Error and stopped have no advertised scheduler.
Publication can fail or observe stop on the calling thread.

The forwarding query `get_vector_scheduler` (tag `get_vector_scheduler_t`)
reads a public `vector_scheduler` from the receiver environment. An explicit
property takes precedence. Without one, the query is available only when
`get_scheduler` resolves to a `vector_scheduler`. A task scheduler alone
does not identify a vector view. A start scheduler supplied by `starts_on`
is distinct from the current scheduler.

```cpp
namespace ex = flow::execution;
auto ves = pool.get_vector_scheduler();
auto work = ex::read_env(ex::get_vector_scheduler)
          | ex::write_env(ex::prop{ex::get_vector_scheduler, ves});
auto result = ex::sync_wait(std::move(work));
```

The property leaves the current scheduler intact. Reading it does not
schedule work or certify an ISA. The query returns a copy without blocking,
allocating or throwing. Custom properties must support a nonthrowing read
and copy of the public handle. Concurrent reads of an immutable property
are safe. Keep the pool alive through all uses of the returned handles.

### Dispatch through the receiver environment

Include `<flow/execution/hosted.hpp>` and link `flow::execution_hosted`.
The Flow extension `dispatch_on_vector` works with any registered
`flow::cpu::kernel_handle`. A handle borrows its pool. Keep the pool
alive until every operation retires, and respect the [buffer access and
stop rules](cpu.md#bindings-and-completion) of the native kernel.

```cpp
namespace ex = flow::execution;
auto direct = ex::dispatch_on_vector(kernel, bindings, options);
auto work = ex::just(bindings) | ex::dispatch_on_vector(kernel)
          | ex::then([] { return 42; })
          | ex::write_env(ex::env{ex::prop{ex::get_scheduler, task},
                                  ex::prop{ex::get_vector_scheduler, ves}});
```

The direct form defaults the options. The closure accepts the handle
alone or the handle and a typed `flow::cpu::dispatch_options`. Braces in
`dispatch_on_vector(kernel, {})` mean empty bindings. Every reachable
success of a pipe must supply exactly one `flow::cpu::kernel_bindings`.
Values and capturable references are accepted. A reference is copied
into owned storage at delivery. Capture copies lease handles, never the
buffer payload. Upstream errors and stopped pass through without needing
a vector scheduler.

Construction is lazy and nonthrowing for the direct form. Connection
resolves `get_vector_scheduler` anew, without scheduling or caching the
answer. A malformed explicit property blocks fallback. Neither discovery
nor connection publishes a kernel. The direct operation uses the same
fixed storage as `dispatch` and adds no allocation or blocking. The pipe
uses the storage of a `let_value` composition, including the decayed
arguments and a variant of child operations. It inherits predecessor
capture, allocator, exception and stop behavior. The factory moves the
captured bindings without throwing. An exception channel is possible
when supplied by the predecessor or by a potentially throwing nested
connection. Connect distinct operations for concurrent starts, and start
each operation exactly once. Preserve all lease obligations through
retirement. A terminal receiver may destroy its operation inline.

A successful input makes one dispatch attempt. The direct completions
are `set_value_t()`, `set_error_t(flow::cpu::dispatch_error)` and
`set_stopped_t()`. Admission errors stay typed and are never retried.
A proven value route reports the selected vector scheduler with the
receiver environment. No scheduler is inferred from the handle alone,
or advertised for inline error or stop. A reachable `let_value` sees
the proven VES as start scheduler while the current task scheduler and
forwarding properties remain available.

## Resource extensions

Include `<flow/execution/extensions.hpp>` and request both
`execution` and `extensions`. All functions below use `flow::execution`.
Connect once per consumed sender. Keep the receiver's borrowed resources
alive through completion. Connection may allocate or throw unless the
operation explicitly requires nonthrowing preparation. Never start the
same operation twice.

- [`bounded_consume<Item>`](bounded-consume.md) reserves capacity before
  pulling input and holds each item through child retirement.
- [`async_semaphore` and `async_acquire`](semaphore.md) provide FIFO grants
  and move-only `async_semaphore::permit` ownership. Acquisition can complete
  inline or on another caller. Nested releases and closes defer queued
  callbacks to a same-thread drain. Close stops queued and future requests.
- `bounded_queue<T>` retains the caller-backed and owned storage choices.
  Use `async_push` and `async_pop` with an environment providing a scheduler.
  A wait supplies one. Stop can withdraw a pending request. A delivery
  error records whether the queue operation committed. Close before
  destruction and retain the queue until all operations retire.
- `finally(primary, cleanup)` captures the primary outcome, runs an
  empty-value cleanup, and forwards that outcome on cleanup success.
  `finally_always` also runs cleanup after a failed capture. Cleanup
  failure supersedes the captured result. `with_resource(acquire, use,
  release)` gives both factories a borrowed handle and releases after use,
  including errors. Forwarding properties, allocator identity and stop
  follow the child environment. Use `unstoppable` to mask stop.
  Cleanup inherits a proven primary completion scheduler and use inherits
  the acquire value scheduler. Successful cleanup replays on its value
  route. A failed capture in `finally` bypasses cleanup on the primary
  route. The public channel query and nested `let_*` expose a scheduler
  only for a proven common delivery. Attributes borrow the sender.
  Release is prepared after acquisition, before use, and can start even
  if creating or connecting use throws. Its factory and connection must
  be nonthrowing and it cannot complete stopped. Release failure takes
  precedence. A dynamic release has no assumed start or delivery scheduler.
  An acquire-only failure can retain the acquire scheduler. A competing
  failure from release prevents that inference. Queries never call factories.
- `split(source)` shares one start and replays its saved result. Shared
  result references borrow the state. `when_any` reports an indexed result
  and requests loser cancellation. `timeout_after(source, scheduler, delay)`
  also waits for losing work to retire. `repeat_n(factory, count)` creates
  a fresh child per iteration. `deliver_on_preserving(source, scheduler)`
  uses one [receiver allocation](handoff.md#storage-at-connect) at hosted
  connect. Its [checked connection](handoff.md#checked-caller-storage)
  takes caller storage. Both preserve the original packet on failed delivery.
  Handle the move-only error before passing it to a copying consumer.
- `any_receiver<Signatures, Queries>` borrows the concrete receiver and
  `any_scheduler<Signatures, Queries>` borrows an lvalue scheduler.
  Keep the original scheduler and its resource alive. The erased handle
  and its schedule sender omit implicit completion scheduler and domain
  queries for all channels. A receiver environment can explicitly provide
  the erased handle through `get_scheduler`.
  `any_sender<Signatures, Queries>` owns a bounded inline model and connects
  as an rvalue. The default `erased_queries<>` exposes no external queries.
  For caller storage, use `requirements<R>()` and `connect_checked` on
  the sender lvalue. A short or misaligned slot leaves both inputs available
  to retry. Destroy the operation before reusing its backing. Ordinary
  connection may throw `std::bad_alloc` and can consume the receiver before
  failure. The inline sender model must fit its size and alignment bounds
  and support nonthrowing construction, move and native connection.
- For nonthrowing connections, compute `static_connection_requirements<S,R>()`
  or `static_split_requirements<S>()`. Bind an aligned byte span to
  `static_operation_storage`, then call `try_prepare_static_connection` or
  `try_prepare_static_split`. Inspect the expected result before starting.
  Keep storage and bytes stationary until `idle()`. Busy, short,
  misaligned and overlapping reservations fail before consuming inputs.
  This storage covers the operation. Child algorithms retain their own
  allocation contracts.
- The optional [signal slot](try_schedule.md) requires its own header and
  exact receiver. Construct and connect outside signal context. The start
  path calls the existing audited one-credit operation. The scheduling
  operation reports successful credit delivery. The bounded
  `try_schedule` operation also declares `would_block` and supplies
  no execution scheduler or domain for that error. Only this narrow
  receiver contract is supported in signal handlers.

## Managed resources

When the installed package provides native runtime support, request
`execution_runtime`, link `flow::execution_runtime`, and include
`<flow/execution/runtime.hpp>`. The hosted task and vector enqueue
overloads also accept handles retained by the runtime. They preserve the
native pool's result types and placement.

The existing file and socket factories return dependent senders.
Include the respective resource headers and use the execution umbrella.
For example, pass `flow::io::read_some_at(file, buffer, 0)` directly
to `then`. Consume the sender at connection and keep buffers valid through
retirement. The file and NET completion types and cancellation race rules
remain those of their resources. `transform_file(runtime, request)` consumes
the request and shares the managed stop-source adapter. `when_quiescent(runtime)`
observes runtime retirement without joining a thread. Both runtime member
forms also compose directly.

An I/O enqueue delivers empty success, `flow::runtime_error`, or
stopped. Success and queued stop run on the I/O owner. An invalid shard,
busy or full publication, pre-stop, and closure can complete inline.
The native I/O operation validates the shard before sampling pre-stop.
Each start makes one native publication attempt. The scheduler binding
advertises only the successful completion resource. Keep the driver available until accepted work retires.

`submit_flow(runtime, view)` returns a sender that connects as an rvalue.
Its terminal alternatives are an owning `flow::runtime_flow_report`,
`flow::graph::flow_error`, `flow::runtime_flow_failure`, and
stopped. Admission rejection returns the original `flow_error` inline.
Pre-stop delivers stopped inline. An accepted flow reports on the I/O
owner. Cancellation after admission uses a `runtime_flow_failure` of kind
`cancelled` and can follow committed effects. A primary stage failure
takes precedence over a later stop. Follow the [native borrowing and
outcome rules](runtime.md#borrowing-and-transfer) for plan arrays, descriptor
bindings, transfer sources and execution contexts. In particular, keep the
submission view valid until the actual native submission returns, even if a
receiver has already run. A rejected transfer remains with the caller.

With an unstoppable token, the adapter adds neither callback registration
nor allocation. With a stoppable token, connection allocates a retained
native stop source and registers a callback. Either operation may throw
according to the selected token and allocation. `start` remains nonthrowing
and registration itself does not submit. The operation retains the source
until native retirement. The callback holds a separate reference through
its stop request, and the submitting frame holds one through the return of
native start. Terminal delivery unregisters the foreign callback before
entering the receiver. An owning report and its leases follow the native
retention rules independently of operation destruction and slot reuse.

See the [compiled vector example](../../examples/vector-dispatch.cpp) for the
receiver properties and the caller-owned kernel and buffer bindings.

## Conditional composition (Flow extension)

Include `<flow/execution.hpp>` and link `flow::execution`.
Use `if_then_else(source, pred, yes, no)` or pipe into
`if_then_else(pred, yes, no)`. The expression tag is `if_then_else_t`.

```cpp
namespace ex = flow::execution;
auto step = ex::if_then_else(
    [](int v) { return v > 0; },
    ex::then([](int v) { return v + 1; }),
    ex::then([](int v) { return -v; }));
auto result = ex::sync_wait(ex::just(41) | step);
```

The sender owns decayed copies of the predecessor, predicate and branch
callables. A copyable closure can be reused or composed with another closure.
Move a single-use closure into the pipeline. Discovery, attribute queries and
connecting the outer graph never invoke the predicate or branch factories.

For each reachable value signature both factories must produce senders
valid in the projected environment. They can be ordinary callables or
adaptor closures. With no reachable value the predicate and factories need
not be callable. Upstream errors and cancellation bypass selection.

On value completion the adapter calls the predicate once with const
lvalue references to the original arguments. Array and function references
decay to pointers for this call and for capture. The predecessor and its
resources remain alive during this call. The adapter then captures the
arguments by decay in a `just` sender and calls only the selected factory.
An lvalue input is copied and an rvalue can be moved. If capture fails,
the predicate has already run and neither factory runs. The adapter
destroys the predecessor after constructing the selected sender and before
connecting it. The selected operation starts after connection succeeds.

Do not retain references to predicate arguments or the temporary seed.
A reference to a predecessor-owned object is safe to inspect and copy
during selection. Decay of a pointer, view or reference wrapper still
borrows its target. Keep that target alive through branch completion.
Start the operation once. Its terminal receiver can destroy the operation.
Synchronize access to state shared between operations.

The output merges both branches and removes duplicate signatures. For
each input, a potentially throwing predicate (including conversion to
`bool`), capture, factory or nested connection adds
`set_error(std::exception_ptr)` at the predecessor site. With a concrete
environment and nonthrowing setup, only errors declared by the senders
remain. Environment-free discovery also covers connections that can throw
under a later domain or allocator. The branch sees the same forwarding
queries, allocator, stop token and scheduler as a corresponding
`let_value` continuation.

A copied argument may still need a move into the seed. Both constructions
must be nonthrowing to omit the capture error. A custom sender should keep
its connection guarantee stable for forwarding receivers with the same
environment. Flow diagnoses a potentially throwing concrete connection
when signature discovery has ruled out setup errors.

A single typed storage area holds the predecessor or one branch operation.
Constructing the selected sender can temporarily require space for its
payload on the stack. Selection adds no heap allocation, synchronization
or blocking. User code, nested senders and exception handling retain their
own costs. Rebuild consumers that store these operations by size.

When an environment is supplied, exact queries use decayed completion
keys. A proven inline branch inherits its input site. For value delivery,
a terminal bound `continues_on(scheduler)` can also prove a destination.
This proof requires a preserved transfer to a run loop or a scheduler
without delegation. An opaque factory or a delegating scheduler can hide
the destination. Two independently bound destinations stay distinct even if they happen
to compare equal at runtime. A channel query requires one proof for all
its keys. Use `signature_scheduler_t<set_value_t(T)>` with a decayed
payload type to query an individual result. Unknown migrations, competing sites and unproven domain rewrites
mask inherited start schedulers. Use a single transfer after the join to
express one common destination. No implicit cancellation polling occurs.
