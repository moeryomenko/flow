+++
title = "Execution"
description = "Connect senders, handle completion and choose where work runs."
weight = 10
+++

Include `<flow/execution.hpp>` and link `flow::execution`. The algorithms, sender types and synchronous waits live in `flow::execution`. Start with [a single value](@/docs/guides/first-value.md).

## Compose a sender

| Goal | Use | Effect |
| --- | --- | --- |
| Produce a value | `just(x)` | Stores the value for later delivery |
| Transform a value | `then(f)` | Passes the result of `f` downstream |
| Start another operation | `let_value(f)` | Connects the sender returned by `f` |
| Recover from an error or stop | `upon_error(f)` or `upon_stopped(f)` | Handles the selected channel and forwards the others |
| Collect several results | `when_all(a, b)` | Joins the inputs and preserves their argument order on success |

[Build a reusable pipeline](@/docs/guides/pipelines.md) to see where `then` and `let_value` differ. When connecting manually, keep the operation state at a stable address, start it once and allow for inline completion. A terminal receiver can destroy the operation during its callback.

## Read the result

`sync_wait` accepts one successful signature. A successful `set_value(42)` yields an engaged optional containing a one-element tuple. A successful `set_value()` yields an engaged optional containing an empty tuple. A stopped completion leaves the optional empty. An exception carried in `std::exception_ptr` is rethrown, and a `std::error_code` becomes a `std::system_error`.

For several possible value signatures, use `sync_wait_with_variant`. For a sender that can only fail or stop, add a recovery step first. See [error and stop handling](@/docs/guides/errors.md) and the [wait contract](https://github.com/moeryomenko/flow/blob/main/docs/api/sync_wait.md).

{% <devlab.callout type="warning" title="Leave a driver available"> %}
The default wait drives its own local loop on the calling thread. Blocking the only worker that can complete the input can stall the entire pipeline.
{% </devlab.callout> %}

## Choose where work runs

`starts_on` schedules the start of the input. `continues_on` transfers the result for downstream work. [Run two loops](@/docs/guides/scheduling.md) to see the distinction. For a hosted loop or pool, use `<flow/execution/hosted.hpp>` and `flow::execution_hosted`. A borrowed scheduler needs a live resource. [Shut down the loop](@/docs/guides/hosted.md) before destroying its owner.

Check the completion channel before relying on affinity. A hosted pool can deliver a pre-start stop or a submission failure inline even when it delivers successful work on a worker.

## Operations and resources

- [Connect and start](@/docs/api/operations.md) with a receiver and an environment.
- [Transform and join](@/docs/api/composition.md) values and handle alternative outcomes.
- [Schedule and transfer](@/docs/api/schedulers.md) between drivers.
- [Manage concurrent work](@/docs/api/scopes.md) with scopes, futures and bulk operations.
- [Use extensions](@/docs/api/extensions.md) for cleanup, deadlines and caller storage.
- [Awaitables and tasks](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#awaitables-and-tasks) cover coroutine frame ownership and stopped propagation. Check [discovery limits](@/docs/compatibility/coverage.md) before relying on automatic awaiter selection.

## Await a sender

`connect` can own a suspended coroutine frame and resume it at start.
`as_awaitable` adapts a sender for a promise. With
`with_awaitable_senders<Promise>`, a successful await yields a value or a
tuple, errors become exceptions and stopped invokes `unhandled_stopped`.
Keep the advertised result and the concrete promise's result consistent,
including reference category. See [the awaitable contract](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#awaitables-and-tasks).

A `task<T, Environment>` owns a suspended coroutine and is consumed as a
sender. It delivers results, exceptions, typed errors or stopped after
frame destruction. The environment can select the allocator and start
scheduler. Connecting a foreign stop token can allocate a callback.

## Detailed contracts

- [Public protocol and algorithms](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md) and [hosted resources](https://github.com/moeryomenko/flow/blob/main/docs/api/hosted.md) describe placement, connections and resource lifetimes.
- [Resource extensions](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#resource-extensions) use `<flow/execution/extensions.hpp>` with both `flow::execution` and `flow::extensions`. Try a [bounded queue](@/docs/guides/queue.md).
- [Stop tokens](https://github.com/moeryomenko/flow/blob/main/docs/api/stop_token.md), [queues](https://github.com/moeryomenko/flow/blob/main/docs/api/queue.md), [cleanup](https://github.com/moeryomenko/flow/blob/main/docs/api/cleanup.md), [delivery](https://github.com/moeryomenko/flow/blob/main/docs/api/handoff.md), [timers](https://github.com/moeryomenko/flow/blob/main/docs/api/time.md) and [type erasure](https://github.com/moeryomenko/flow/blob/main/docs/api/erased.md) detail the underlying resource contracts.
- [Scopes](https://github.com/moeryomenko/flow/blob/main/docs/api/scope.md), [fan-in](https://github.com/moeryomenko/flow/blob/main/docs/api/fan.md) and [policy-bearing bulk](https://github.com/moeryomenko/flow/blob/main/docs/api/bulk.md) include historical native forms. Follow the [migration guide](@/docs/compatibility/migration.md) for current spellings.
- [Signal scheduling](https://github.com/moeryomenko/flow/blob/main/docs/api/try_schedule.md) covers a single audited start path with a specific receiver. Prepare the operation and its storage outside the handler.
