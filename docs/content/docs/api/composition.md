+++
title = "Transform and join results"
description = "Choose an adaptor for each channel and track the lifetime of inputs."
weight = 12
+++

Use `<flow/execution.hpp>` with `flow::execution`. Follow the
[reusable pipeline](@/docs/guides/pipelines.md) and the
[error recovery example](@/docs/guides/errors.md).

## Transform a completion

`then`, `upon_error` and `upon_stopped` select value, error and stopped
respectively. They forward the other channels. A void return gives empty
success. A potentially throwing call can deliver `std::exception_ptr`.

`let_value`, `let_error` and `let_stopped` keep the selected predecessor
data and pass lvalues to the factory. The returned sender can borrow that
data through its completion. It can also change the completion scheduler
and domain. A pipe can compose closures with move-only captures.

## Normalize alternatives

`into_variant` stores a tuple of decayed arguments for each distinct
successful alternative. `stopped_as_optional` turns stopped into an empty
optional on the value channel. `stopped_as_error` delivers its stored error.
Use [the wait contract](https://github.com/moeryomenko/flow/blob/main/docs/api/sync_wait.md#waits)
to choose between `sync_wait` and `sync_wait_with_variant`.

## Join children

`when_all` starts every child and waits for all started children. A failure
or stop requests sibling cancellation. That request can complete children
synchronously. Error takes precedence over stopped. On success, values
follow argument order. Use `when_all_with_variant` to package each child's
alternatives first. Both require at least one child. Use `just()` for an
empty success.

[Two-loop example](@/docs/guides/scheduling.md) ·
[Fan-in and placement](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#scheduling-transitions-and-fan-in) ·
[Caller backing](https://github.com/moeryomenko/flow/blob/main/docs/api/fan.md#caller-backing)
