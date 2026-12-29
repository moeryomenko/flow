# Bounded asynchronous consumption

Request the `execution` and `extensions` components and link both
`flow::execution` and `flow::extensions`. Include
`<flow/execution/extensions.hpp>`. This hosted C++23 extension requires
exceptions. The [pipeline example](../../examples/flow_pipeline.cpp)
also uses `flow::execution_hosted` for two independent run loops.

```cpp
namespace ex = flow::execution;
int next_id = 0;
auto next = [&] {
  std::optional<int> item;
  if (next_id < 24)
    item = next_id++;
  return ex::just(std::move(item));
};
auto process = [&](int &item, std::size_t index) {
  return ex::continues_on(ex::just(), cpu.get_scheduler())
       | ex::then([&item] { return compute(item); })
       | ex::continues_on(output.get_scheduler())
       | ex::then([index](auto value) { store(index, std::move(value)); });
};
auto work = ex::bounded_consume<int>(next, process, 4);
```

Here `cpu`, `output`, `compute` and `store` belong to the application. The
sink runs inside the process sender. Choose each transition explicitly.
The returned sender advertises no completion scheduler.

## Factories and admission

`bounded_consume<Item>(next, process, max_inflight)` captures the two
factories by value. Both must be move constructible. Copies and moves
may throw. A limit outside 1 through
65536 throws `std::invalid_argument`. Connect the resulting sender as an
rvalue. Construction, connection and unstarted destruction perform no
pulls. Start once. Each call to a factory must return a fresh lazy sender.

* `next()` must offer `set_value(std::optional<Item>)`. An empty optional
  ends input successfully. One reservation covers the call, connection,
  start, completion and retirement of the read. There is at most one such
  read, including while its retained state retires.
* For each admitted item, `process(Item&, std::size_t)` must offer
  `set_value()`. Indices start at zero in source order. The same slot
  retains the item through process setup, execution and retirement. A
  stopped or failing operation may discard a fetched item before processing.
  Calls to both factories are serialized as lvalues and may switch threads.
  Process operations can overlap and finish in any order.
* Both children may also offer stopped and typed error channels. The
  optional and each error are delivered by value or mutable rvalue.
  Item and errors require nonthrowing move construction and destruction.
  Use independent owners. The handoff ownership checks reject common
  views, raw pointers and reference wrappers. A hidden borrow in a custom
  type remains the caller's responsibility.
* Signatures and connection are checked in the actual forwarding environment.
  Both children share one internal `inplace_stop_token`. Scheduler, allocator
  and other forwarding queries survive, with a slot-local retirement hold.
  Borrowed environments remain borrowed. Keep owners alive through their
  last use. The parent token must support nonthrowing callback registration
  and synchronized retirement, including deregistration from the callback.

## Completion, stop and errors

Success sends `set_value(consumption_report)`. All fields are
`std::size_t`. `received` counts nonempty reads, `started` counts processors
started, `completed` counts successful processors, `next_starts` includes
the EOF read and `peak_occupied` counts the largest simultaneous reservation
total. The engine rejects another pull before its counter could wrap.
Each read adds at most one to each other total, which also bounds indices.

An error sends `set_error(consumption_error<E>)` with these fields.

| Field | Meaning |
| --- | --- |
| `phase` | `consumption_phase::next`, `process`, `next_setup` or `process_setup` |
| `cause` | Original owning error of type `E`, including I/O effects or a move-only delivery packet |
| `index` | `std::optional<std::size_t>` engaged for process failures, including setup |

A throwing factory or child connection supplies `std::exception_ptr` as
the setup cause. Counter exhaustion supplies the same type with
`std::overflow_error`. The first error published under the control mutex
wins, even after stop. Later owners are destroyed during drain. Scheduler
rejection (including busy and queue full) follows the error path. There is
no implicit retry, effect rollback or scheduler reservation.

Registration finishes before admission. Pre-stop invokes neither factory.
Parent cancellation, an independent child stop or an error closes admission
and requests child stop once. An already selected factory or start can
race cancellation. The driver checks again after connection. EOF alone
allows existing work to finish normally. After drain the receiver gets
the winning error, otherwise `set_stopped()` if stopped, otherwise success.
Once the driver commits the terminal decision, further stop requests
have no effect. A child that ignores stop may delay completion indefinitely.

## Lifetime, progress and storage

Keep a started operation alive until terminal entry. Its receiver may
destroy the facade there. A driver holds the control through active calls
and defers inline completion processing until start or cancellation returns.
Retiring a child first destroys the public operation and then waits for
Flow's retained controls, including resource cleanup, race losers and
handoff tails. Only then can the driver destroy the item and return the
slot. The parent waits for every reservation, so a scope joining the
consumption also covers those borrows. Custom senders must end all
unregistered borrows at terminal entry and preserve the retirement
dependency for retained Flow controls. Never export an item reference.

An independently owned lease or retained delivery packet can escape. Its
original resource charge and allocator lifetime travel with that owner.
Keep borrowed stop sources alive through registration and request calls,
and synchronize shared application data and cross-thread deallocation.
The report and error are ordinary values. Synchronize concurrent mutation.

Connect checks the slot size product and can throw `std::length_error`.
It selects the receiver allocator, defaulting to `std::allocator<std::byte>`
only for an absent query. By default one shared control and one fixed array of typed
slots use this allocator. A failed allocation propagates from connect
before start. The engine uses intrusive free and ready lists and allocates
no per-item control. Children, factories and user callbacks have their own
storage costs. The window bounds reservations, independently of input length.
The count-only overload imposes no byte limit on variable payloads, source prefetch, retained
outputs or scheduler queues.

Any notifying thread may drive progress. Mutex acquisition and callback
retirement can block. No user operation runs under the engine mutex.
Inline repetition uses constant driver stack and can occupy a thread
indefinitely. No time, fairness or preemption guarantee applies.

## Window policies

The Flow overload `bounded_consume<Item>(next, process, limits, measure, commit)`
accepts `consumption_limits{max_inflight, max_bytes, reserve_per_pull,
max_reorder, storage}`. The following example permits at most two occupied
slots even when all items finish out of order.

```cpp
auto work = ex::bounded_consume(
    ex::iterate(std::vector{1, 2, 3}),
    [](int &x, std::size_t) { x *= 2; return ex::just(); },
    ex::consumption_limits{4, 16, 4, 1},
    [](const int &) noexcept { return std::size_t{4}; },
    [](int &x, std::size_t i) noexcept { store(i, x); });
```

Here the application supplies a nonthrowing `store`. The count-only
overload keeps its original signatures and omits the policy state.

| Field | Default and contract |
| --- | --- |
| `max_inflight` | Required, 1 through 65536 |
| `max_bytes` | `SIZE_MAX`, sum of outstanding logical charges |
| `reserve_per_pull` | Zero disables charging only with the default budget and no measure. Otherwise choose a positive value at most `max_bytes`. |
| `max_reorder` | 65535, in the range 0 through 65535. Applies with a commit callback. |
| `storage` | Null selects allocator-backed slots. A non-null pointer borrows one exclusive slot buffer. |

Invalid combinations throw `std::invalid_argument` at construction. The
driver reserves before scheduling, acquiring a permit or calling the
factory. After pull retirement it may reduce the charge once using a
nonthrowing `measure(const Item&)` convertible without throwing to
`std::size_t`. Zero weight is valid. An excess produces an indexed
`process_setup` error with a `std::length_error` exception. Omitting
measurement keeps the full charge. Processing, retention and commit must
respect the measured upper bound. Flow never silently increases a charge
or inspects subsequent payload mutations. This bounds declared weight only.
RSS, source prefetch, scheduler queues and separate owners are outside it.
EOF, failure and cancellation return reservations on retirement.

The optional nonthrowing `void commit(Item&, std::size_t)` runs on the
driver after successful process retirement in input order. The window is
capped at `max_reorder + 1` including the missing head. Zero serializes
work. Slots embed a ring of pointers. Each entry checks the full index
before use. Insertion and selection take constant time. Cancellation scans
the ring once to discard pending items. An already selected commit may
finish. Commit runs outside the mutex and may request stop. The item,
charge and any permit remain reserved through commit and item destruction.

### Caller storage

Call `sender.slot_requirements<Receiver>()` for the `bytes` and
`alignment` of the exact slot array in a `consumption_layout`. Use the
same sender and receiver types and count at connect. The layout depends
on compiler, profile and child operations. Do not persist it across builds.
An unrepresentable size throws `std::length_error`.

Construct a noncopyable `consumption_storage` from an aligned writable
`std::span<std::byte>`. Give each range a single handle. It must not
overlap any other active object or leased buffer. Keep both handle and
backing alive until control destruction, including retained tails.
`busy() const noexcept` is a thread-safe observation. Connect atomically
claims the handle. A short or misaligned span throws `std::length_error`.
Concurrent use throws `std::logic_error`. Partial construction rolls back
the lease. The shared control still uses the receiver allocator. There is
no heap fallback for slots. As with the report, synchronize mutation of
options and layouts.

### Admission

`admit_on(scheduler, next)` stores both arguments by value. Each call
on this lvalue factory schedules before invoking `next`. The returned
sender borrows the factory. Keep it at a stable address through retirement,
as the pump does. Scheduler error or stop skips the factory. The forwarded
token is checked again after scheduling. The scheduler determines where
admission runs and makes no promise about later processing.

`admit_with(quota, next)` takes an `async_semaphore&` and owns `next`.
Pass the result to `bounded_consume<Item>` or `from_next<Item>`. Each
reservation uses `async_acquire(quota)` before calling the factory.
Multiple consumers can share one quota. Keep it alive until all consumers
and permits retire. Closing the semaphore stops waiting admissions.
Already granted work may drain. Neither adapter adds a worker or waits
synchronously for capacity. Exceptions in deferred factory invocation
or nested connect become pull errors in phase `next`.

## Sequence senders

This is a Flow extension. The [compiled example](../../examples/flow_sequence.cpp)
uses two run loops, a delayed acknowledgement and early cancellation.

A `sequence_sender` is movable and advertises a nested
`sequence_sender_concept` derived from `sequence_sender_tag`.
`subscribe_t` dispatches `subscribe(std::move(sequence), receiver)` to
the source member. The returned operation owns the receiver at a stable
address. Start it once and keep it alive to terminal entry. Construction
and subscription can throw while moving arguments or allocating control
storage. They make no offers. No hidden worker drives a subscription.

For each item, `set_next_t` calls `set_next(receiver, item_sender)` on an
lvalue receiver via its member. Return a lazy acknowledgement sender.
Use `then`, `let_value` or a scheduler transition to process the item,
or return `just()` to discard it. Success must be `set_value()`.
Both paths accept a nonempty acknowledgement set containing only errors or stop. Errors obey the
ownership rules above. The built-in sources check signatures and connect
in the same forwarding environment. They propagate parent cancellation
through an internal stop token and preserve forwarding queries such as
the allocator.

There is at most one outstanding offer. The next pull and the terminal
wait for acknowledgement retirement, including registered borrows.
A pre-stopped parent prevents even the first offer. Stop while a child
runs requests cancellation and drains it. The receiver gets exactly one
`set_value()`, `set_stopped()` or `set_error(consumption_error<E>)`.
Acknowledgement failures have phase `process`. Throwing `set_next` or
connect has phase `process_setup` with `std::exception_ptr`. Both carry
the item index. A failure takes priority over stop. See the pull phases
above for failures before an offer. The terminal may destroy the operation.
Synchronize external state across notifying threads.

* `sequence_one(sender)` owns one arbitrary lazy sender, including an
  error sender. It uses a single allocator-backed control independent
  of the pull pump. Its item index is zero.
* `from_next<Item>(next)` owns the factory and uses a one-slot pump.
  `iterate(vector)` owns its vector and moves each item once out of the
  container. It supports move-only owners and excludes `vector<bool>`.
* `transform_each(source, f)` owns the source and a copy-constructible
  function with a nonthrowing move constructor, as required by the
  receiver that stores it. Each offer lazily applies `then` with a fresh copy. A skipped
  sender never invokes the function.
* `bounded_consume(source, process, options...)` accepts the pull sources
  returned by `from_next` and `iterate`. Mapped pull sources can preserve credits. Other sources use the
  single-credit adapter described below.

## Await discovery

See [promise lookup](execution-v2-inventory.md#awaitable-discovery) for
the portable fallback and its limitations.

## Experimental composition

The patch extends flow::execution in the existing extensions header.
All factories consume their argument by value. Moving a view preserves any
borrows it has. Create one operation per pipeline and synchronize application
state shared between concurrent operations. Construction, allocation and
connect can throw. The existing pull, process, cancellation, and retirement
rules apply unless specified below.

* item_types lists possible item senders. Use item_types_of_t<S,E> or
  get_item_types.operator()<S,E>() for compile-time discovery. A custom
  source can define item_types_for<E> or specialize sequence_traits.
  sequence_sender_in checks these items in the forwarded child environment.
  sequence_receiver_of checks the offers. sequence_sender_to additionally
  requires subscribe. These experimental queries do not promise full
  substitution safety for arbitrary ill-formed adaptor bodies.
* adapt_each receives the item sender. It may add asynchronous stages.
  transform_each keeps its value mapping interface. A chain of eligible
  synchronous maps lowers into the pull before process, preserving slot
  and quota limits. Mapping failures are then pull failures. The map can
  execute at pull completion. The mapped value must fit its reservation.
* bounded_consume(sequence, process, count) otherwise subscribes with a
  single credit. A serial source must respect ACK retirement. The process
  receives the owned values as lvalues followed by the index, including
  the index alone for void items. The tuple uses the receiver allocator
  and lives until the next offer or terminal. ACK errors retain their
  declared types. Unknown source errors are wrapped in exception_ptr. A push source reports no pull starts.
  This path rejects unsupported options instead of ignoring them.
* empty_sequence<T>() is typed. empty_sequence() has no offers, needs no
  set_next and reports an earlier stop. ignore_all_values drains all
  item arities to a void sender. iterate retains the vector overload.
  Other forward ranges follow views::all ownership. Keep lvalues and
  borrowed backing alive through retirement. Rvalue owners permit
  moving a noncopyable element. Proxy references are excluded.
* filter_each, take and take_until accept ranges or serial sequences. The stop predicate excludes the boundary
  element. batch keeps a partial tail. window uses width, stride and an
  optional partial flag, default false. Each window owns a vector and may
  overlap the previous one. Counts must be positive for width and stride.
* bounded_transform composes a synchronous transform with a consumer.
  bounded_reduce calls a nonthrowing ordered reducer after preparation.
  Its accumulator is borrowed until terminal entry. Already committed
  updates remain visible after cancellation.
* bounded_merge_each(outer, process, K) consumes up to K pull children at
  once, one active process per child. A push outer source stays serial.
  The copied processor receives item, outer index and inner index. The
  report counts child sequences. Child errors retain nested indices on
  the typed pull path. Child lifetimes and quotas must be independent.
  Reacquiring an exhausted outer quota inside the child can stall progress.
  bounded_merge takes a homogeneous vector of sources.
* async_commit(factory) replaces the synchronous commit callback. It must
  return a sender with void success, error or stop. One commit may run at
  a time. A slot retains bytes and permits through commit retirement.
  An exception at setup is commit_setup, a child error is commit. A stop
  drains the active commit and discards pending slots. The completed field
  counts successful processing exactly once. buffer(source, deliver, K)
  uses this path to prefetch up to K items including the active delivery.
* retry<N>(factory) is lazy. N counts all attempts. Only error completion
  triggers another attempt. The caller must ensure replay is safe. The
  prototype instantiates N levels and is intended for small bounds.
  rate_limit(scheduler, delay, next) delays each pull, including the first
  and EOF. It requires schedule_after, borrows a stable factory during
  execution and does not share rate state between consumers.

### Nested admission

Admission wrappers run from the outside in. For example,
`admit_on(s, admit_with(q, next))` schedules before requesting the
permit. Reversing the wrappers holds the permit while waiting on the
scheduler. A stop check follows each successful admission. Failure, close
and cancellation follow the child completion channel. Permits belong to
the slot until the last retirement, including asynchronous publication.

Keep all semaphores alive until the operation retires. Supply nested
semaphores in strictly increasing `std::less<async_semaphore *>` order,
outermost first. Construction throws `std::invalid_argument` for repeated
or descending acquisitions, even across a scheduling step. The slot
releases them in reverse order. A callback must not wait on a resource
already held by its own slot. Hidden acquisitions inside user code cannot
be inspected by this check.


### Sequence subscriptions and selection

`ignore_all_values(source)` subscribes once in the exact receiver
environment. It starts each offered sender and discards all values
without keeping a value tuple. Its success channel is void. Errors and
stops follow the subscription, including typed indexed ACK errors.
It uses one serial credit, with no background thread or blocking wait.

Item metadata is a type-only query. An explicit `sequence_traits<S,E>`
specialization overrides the source's `item_types_for<E>`. Duplicate
alternatives collapse in first occurrence order. The receiver probe
checks subscription usability and item signatures in the forwarded
environment. The actual receiver must also accept the terminal channels
and connect every ACK. A custom source must constrain its own templates
so that invalid calls fail substitution.

Use `source | adapt_each(fn)` to change the item sender or
`source | transform_each(fn)` to map values. The first stores one
possibly move-only function per subscription and invokes it on each
offer. The second copies its function per item. These rules also apply
to the two-argument forms. Use sender adaptors inside the function to
select schedulers and environment. None of these adaptors creates a
thread. Share mutable state only with external synchronization.

The serial sequence forms of `filter_each(pred)` and
`take_until(pred)` start each item once, then inspect const references
to its values. A skipped item completes its ACK without offering a
downstream item. Exceptions use the ACK error path. `take(n)` does
not subscribe at zero. Its last successful ACK requests an upstream
stop before another read. Only a local break becomes success, after
drain and a final parent stop check. Predicates, subscriptions and
inline ACKs run on the calling thread until a sender transfers control.

### Erased and merged sources

`any_sequence_of<item_types<I...>, Terminals, E>` consumes its source
and is move-only. Supply `completion_signatures<set_value_t(),
set_stopped_t(), set_error_t(consumption_error<T>)...>` in that order.
Include each ACK error type. Setup also requires the exception_ptr
error channel. The default contract requires the exact receiver environment E (default
`env<>`). This keeps forwarding queries, the stop token and retirement
context intact. Small nothrow-movable sources fit inline. Larger or
over-aligned sources use allocate_shared with the optional constructor
allocator. Subscription and ACK operations use the receiver allocator
and stay at stable addresses. Construction and setup can throw. The
allocator resource must outlive all owners. Destroying an unstarted
operation discards its work. A moved-from source cannot be subscribed.

To advertise a fixed query list, use
`sequence_env<prop<Query, Value>...>` as E. For example,
`sequence_env<prop<get_stop_token_t, std::stop_token>>` copies the token
from a receiver that can also supply other properties. Each tag must
support default construction and the query and conversion to an owned
value must be nonthrowing. Use distinct tags and nothrow-copyable values.
A missing required property rejects subscription. Only the listed queries
are visible to the erased producer. Omitting the allocator selects standard
allocation inside that producer. Include all properties the producer
depends on. A copied allocator still borrows its resource.

### Flattening through subscribe

`merge_each(outer, k)` and `outer | merge_each(k)` expect each successful
outer item to supply one sequence. `merge(vector, k)` consumes a vector of
children. `flat_map(source, factory, k)` and `source | flat_map(factory, k)`
pass the successful values of each item to a factory returning a sequence.
The factory may take zero or several arguments. All forms default to one
child and reject a zero bound before reading. Each result is itself a
sequence. Discovery takes the unique union of child item senders.

```cpp
namespace ex = flow::execution;
auto stream = ex::iterate(std::vector{1, 2, 3})
            | ex::flat_map([](int v) {
                return ex::sequence_one(ex::just(10 * v));
              })
            | ex::take(2);
auto work = ex::ignore_all_values(std::move(stream));
```

The general path subscribes to the outer source. Starting its ACK queues
the offered sender for a child credit. A grant admits one item. Its
successful completion subscribes to the child. A separate FIFO semaphore
admits one call to downstream `set_next` and holds that credit through ACK
retirement. The child forwards the leaf sender without starting it.
Releasing a credit transfers it directly to the oldest waiter. No user
code runs under the semaphore lock. Synchronous grants to queued waiters
use an iterative dispatch loop.

A direct pull outer can have k children active even if they only support
subscription. Each child can be waiting for its own next item. A pull source in
`flat_map` can also fill k child slots. A pending downstream ACK delays
admission to the factory until the receiver returns its offer credit.
A source issuing one offer at a time retains that limit.
The outer ACK returns after its child's terminal and registered holds.
A custom producer owns outstanding offers, must drain all started ACKs
before its unique terminal and must propagate errors ahead of stop.
A producer that can issue concurrent offers must synchronize its own
bookkeeping. Its callbacks and factory invocations can overlap. Use a
thread-safe factory in this case. No total order across children is
promised. The child count does not bound bytes or storage already held by
a push producer.

The subscription owns the receiver at a stable address. The mapper is
shared by dependent item senders and may be move-only. Its shared
allocation occurs when constructing the adaptor result. Subscription and
operation storage use the receiver allocator when available. Setup can
throw. After start, exceptions during item connection, mapping, child
subscription or offer setup reach the error channel. An internal stop
source links outstanding work to parent cancellation. Stop or failure
requests cancellation before returning credit. A grant checks stop before
starting its work. The upstream driver selects the first published error,
drains outstanding ACKs and then delivers a single terminal. The operation
can be destroyed on terminal entry. Exact-environment children that
cannot accept an overlay retain their original environment and can delay
drain if their own work ignores cancellation.

Each indexed driver adds its own error index. A custom source with
additional direct errors can declare `terminal_signatures_for<E>` as
completion signatures containing those error types. Serial consumers report
a direct outer error with an empty index. Use owned, nonthrowing
movable causes. Undeclared causes outside the known channels travel as
`std::exception_ptr`. The general path provides a count bound. For logical
bytes and commit policies use the corresponding bounded pull algorithms.

When both levels are lowerable pulls, `merge_each` and `merge` retain the
specialized pull implementation. They use one global offer credit through ACK
retirement. The bounded overloads taking
`merge_limits{k, l, bytes, reservation}` keep at most k children,
one pending item per child and at most l globally. A fixed positive
reservation limits the global count further to floor(bytes/reservation).
This bounds logical charges, excluding producer storage. The shared
semaphore is allocated at construction. Its rank is after all outer
permits and before all child permits, independent of the address of
that private semaphore. Public child permits must follow the outer
permits in address order. Reusing an outer permit or reversing the
order fails child setup before waiting. The last held public permit travels
through the processing environment, including nested merge ACKs.
Custom producers must forward queries and avoid reacquiring permits
outside the bounded driver. Each inner pull acquires
before reading and releases after retirement. Queued waiters are FIFO.
A child failure or cancellation closes the private window before it
releases its credit and requests cancellation of its siblings. The outer
driver waits for child retirement and gives errors priority over stop.
Progress requires each admitted pull and ACK to finish, and each
inline child to yield or finish so the outer driver can subscribe the
next child. There is no fairness guarantee against an infinite inline
source. Callbacks for distinct children may overlap. The outer report
counts children. Inner errors retain their own phase and index inside
the outer indexed error. Parent cancellation and errors drain both
levels before the single terminal.

For chains of `adapt_each` over a lowerable pull sequence, the count or
`consumption_limits` overload of `bounded_consume` runs the adapted
sender inside the admitted process slot. The original factory,
reservation and permit remain attached to that slot. Materialized
results use the forwarded allocator and retire with the slot.
Concurrent completions can invoke the downstream process concurrently.
Serial push producers must await the previous ACK and its retirement.
Their own allocations before offering an item are outside the bound.
Use the count overload for these producers. A policy requiring
pre-admission cannot be satisfied by an arbitrary external push.

### Ordered algorithms and windows

For pull sources, `bounded_transform` accepts a synchronous value mapper
or a copyable mapper returning a sender. An asynchronous mapper receives
the input as an lvalue. Its operation shares the processing credit with
the subsequent process sender. `bounded_reduce` with an rvalue accumulator
owns the accumulator and returns it by value on success. A nonthrowing
reducer modifies it in input order after each preparation retires. Empty
input returns the initial value. An lvalue accumulator remains borrowed
and that overload returns the report.

The range overloads of `window` and `batch` require a viewable decayed
range and copy elements from its references. An initializer list cannot
own the backing array for a deferred read. Use an owning vector instead.
A view still borrows its underlying elements for the entire subscription.

`buffer(source, capacity)` uses the ordered asynchronous commit path to
offer one item at a time. At most capacity slots can be occupied, including
the outstanding ACK. `batch(source, n, partial, bytes)` and
`window(source, width, stride, partial, bytes)` accept lowerable pulls,
including asynchronous factories. They serialize reads, offer owning
vectors and wait for ACK retirement. Batch flushes by default. Window
drops incomplete tails by default. Only normal EOF can flush a tail.
Overlap requires copyable values. Disjoint groups permit move-only values.
The optional logical byte ceiling counts width elements and one retained
overlap suffix, using sizeof(T) per element. Vector capacity, external
allocations and the producer are outside that charge. Invalid sizes or
budgets throw before start. Allocation and copy failures during processing
use the operation error channel. None of these algorithms waits on a
thread or changes scheduler unless a supplied sender does.

### Timers and retries

`retry<T>(attempts, factory, replayable, backoff)` returns a sender
of T. The positive runtime budget includes the first call. The factory
runs once per attempt and returns a sender of T. On error the classifier
receives the cause by const reference. Return true only if repeating
the operation is safe, including after any externally visible effects.
A stopped completion never retries. The backoff factory receives the
one-based number of the failed attempt and returns a void sender, for
example a virtual scheduler timer. Its own failure ends the operation.
Only one attempt or timer is active. The bounded driver releases it
before advancing, also for inline completions. Final errors use the
indexed consumption error channels. The operation owns the result and
callables. Exceptions during setup follow the ordinary pump rules.

`rate_quota<Duration>(interval, burst)` is a shared, noncopyable
reservation clock. Use positive intervals, a positive burst and a
signed integral duration representation. `rate_limit(scheduler, quota,
next)` borrows that quota. Keep it alive until all consumers retire.
The scheduler supplies a nonnegative monotonic time via `now()` and
a cancellable `schedule_after` sender. Use one clock domain per quota.
Each read, including the EOF probe, reserves one start under a short
mutex. Available burst credit runs immediately. A cancelled timer does
not refund its reservation. Overflow or negative clock readings fail
setup. This admission policy neither sleeps nor limits processing
concurrency. Use a separate consumption window for that bound.
