+++
title = "Manage concurrent work"
description = "Join associations, observe eager work and choose a bulk execution policy."
weight = 14
+++

Include `<flow/execution.hpp>` and link `flow::execution`. For a concrete
join of two senders, see [when_all](@/docs/guides/scheduling.md).

## Close and join a scope

A `simple_counting_scope` token borrows the scope. `associate` acquires an
association when creating the sender. The operation retains it until
destruction. `close()` prevents new associations. `join()` completes inline
with no outstanding work. Otherwise the receiver's start scheduler delivers
the join after the final association retires. Destroying a used scope before
it joins calls `std::terminate`.

`counting_scope` adds `request_stop()`. Its token forwards scope and
downstream stop. A pending stop request keeps the join open until callbacks
finish accessing the source.

## Start work eagerly

`spawn` starts eligible empty-success or stopped senders. `spawn_future`
returns a consuming sender for the result. Both require an accepted
association and can use the environment or sender allocator. Abandoning a
future requests stop for a running child. The observer may finish before a
child that ignores stop. The child retains its storage and association through
retirement.

## Run a bulk operation

`bulk`, `bulk_chunked` and `bulk_unchunked` take a standard execution policy,
an integral shape and a copyable callable. The portable default runs on the
agent delivering the child value. The chunked form calls one nonempty range
for a positive shape. The unchunked form calls once per index. Arguments
are lvalues. A throwing invocation delivers `std::exception_ptr`. Child
errors and stopped pass through.

[Public scopes and bulk](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#bulk-execution-and-scopes) ·
[Checked scope storage](https://github.com/moeryomenko/flow/blob/main/docs/api/scope.md#checked-caller-backed-forms) ·
[Policy-bearing extension](https://github.com/moeryomenko/flow/blob/main/docs/api/bulk.md)
