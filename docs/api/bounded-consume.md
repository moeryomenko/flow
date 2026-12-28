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
only for an absent query. One shared control and one fixed array of typed
slots use this allocator. A failed allocation propagates from connect
before start. The engine uses intrusive free and ready lists and allocates
no per-item control. Children, factories and user callbacks have their own
storage costs. The window bounds reservations, independently of input length.
It imposes no byte limit on variable payloads, source prefetch, retained
outputs or scheduler queues.

Any notifying thread may drive progress. Mutex acquisition and callback
retirement can block. No user operation runs under the engine mutex.
Inline repetition uses constant driver stack and can occupy a thread
indefinitely. No time, fairness or preemption guarantee applies.

Weighted byte reservations, ordered output with a reordering budget,
managed runtime admission and checked caller storage remain separate
work. This extension has no graph frontier or managed credit contract.
