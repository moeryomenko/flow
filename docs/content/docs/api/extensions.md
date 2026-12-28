+++
title = "Use resource extensions"
description = "Control queue delivery, cleanup, timers and checked storage."
weight = 15
+++

Include `<flow/execution/extensions.hpp>` and link both `flow::execution`
and `flow::extensions`. These project bindings use `flow::execution`.
Connection may allocate or throw unless preparation explicitly requires
nonthrowing operations. Connect once per consumed sender and retain borrows
through completion.

## Limit concurrent operations

Construct `async_semaphore slots(4)` for four concurrent owners.
`async_acquire(slots)` is lazy. A successful receiver gets a move-only
`async_semaphore::permit`. Hold it for the duration of the work, then call
`reset()` or let it go out of scope. `try_acquire()` returns an optional
permit. Pending requests receive grants in FIFO order. Cancellation or
`close()` can complete them with stopped. Keep the semaphore alive until all
operations, permits and calls retire. Returning a permit can run another
receiver synchronously. Nested releases and closes can return before their
queued callbacks run on the same thread. See the [semaphore contract](https://github.com/moeryomenko/flow/blob/main/docs/api/semaphore.md).

## Manage delivery

`async_push` and `async_pop` need an environment with a scheduler. A wait
supplies one. Stop can withdraw a pending request. A delivery error records
whether the operation committed. Close the queue and wait for operations to
retire before destruction. For the synchronous resource API, see
[the bounded queue example](@/docs/guides/queue.md).

`deliver_on_preserving` uses one allocation from the receiver environment
at hosted connection. For a nonthrowing connection use
`static_connection_requirements` and `try_prepare_static_connection` to
supply caller storage. A retained delivery error keeps the storage busy.
A borrowed allocator must remain usable until the last envelope is destroyed.
Handle the move-only error before passing it to a copying consumer.
`split` shares one start and replays its saved result. References borrow
that shared state.

## Clean up or set a deadline

`finally` captures the primary outcome, runs empty-success cleanup and
forwards the outcome on cleanup success. `finally_always` also handles a
failed capture. Cleanup failure supersedes the captured result.
`with_resource` lends the handle to use and release factories, including
on errors. `unstoppable` masks stop.

`when_any` reports an indexed result and requests loser cancellation.
`timeout_after` waits for losing work to retire. `repeat_n` creates a
fresh child per iteration.

## Schedule from a signal handler

On the audited Linux x86-64 configuration, request `try_schedule` and
`execution` with C++26. Prepare, connect and publish the state outside
the handler. Only the exact receiver and audited start path have the
[signal guarantee](https://github.com/moeryomenko/flow/blob/main/docs/api/try_schedule.md#thread-and-signal-requirements).
A slot has one credit. Consume its notification before rearming it outside
the handler.

## Erase a type or supply storage

`any_receiver` and `any_scheduler` borrow their concrete objects.
`any_sender` owns a bounded inline model and connects as an rvalue.
For caller storage, query `requirements<R>()` and use `connect_checked`
on the sender lvalue. A rejected slot leaves the sender available.

For static preparation, calculate `static_connection_requirements` or
`static_split_requirements`. Bind an aligned span to
`static_operation_storage`. Check the expected result of
`try_prepare_static_connection` or `try_prepare_static_split` before
starting. Keep the storage and bytes stationary until `idle()`.

[Public extensions](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#resource-extensions) ·
[Queue](https://github.com/moeryomenko/flow/blob/main/docs/api/queue.md) ·
[Cleanup](https://github.com/moeryomenko/flow/blob/main/docs/api/cleanup.md) ·
[Delivery](https://github.com/moeryomenko/flow/blob/main/docs/api/handoff.md) ·
[Time](https://github.com/moeryomenko/flow/blob/main/docs/api/time.md) ·
[Erasure](https://github.com/moeryomenko/flow/blob/main/docs/api/erased.md) ·
[STATIC](https://github.com/moeryomenko/flow/blob/main/docs/api/static.md)
