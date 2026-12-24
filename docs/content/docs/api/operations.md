+++
title = "Connect and start an operation"
description = "Keep receiver state and borrowed environments alive through terminal delivery."
weight = 11
+++

Use `<flow/execution.hpp>` and `flow::execution`. A sender describes work.
A receiver supplies the environment and handles the outcome. The operation
state connects the two. See [the first pipeline](@/docs/guides/first-value.md)
for a wait that manages the state for you.

## Describe the completion channels

Use `sender_tag`, `receiver_tag` and `operation_state_tag` for the
corresponding concept aliases. The sender's static consteval
`get_completion_signatures<Self, Env...>()` takes zero or one environment
type. With an environment, the library transforms the sender before choosing
the member. Check the [discovery profile](@/docs/compatibility/profiles.md)
before relying on a dependent signature.

A receiver must move without throwing. Provide nonthrowing members callable
on a non-const receiver rvalue for each advertised completion. A final class
cannot model the receiver contract. Handle `set_value`, `set_error` and
`set_stopped` according to the actual signatures.

## Own the operation

1. Call `connect(sender, receiver)` in stable storage. Connection can copy or
   move captures, use the receiver's allocator and throw. Destroying the
   state before start releases it without executing the sender.
2. Call `start(operation)` once on a non-const lvalue. Start is nonthrowing.
   Delivery can happen before the call returns. Keep the state, receiver
   dependencies and all borrows alive through terminal entry.
3. A terminal receiver may destroy the operation. Copy or move any payload
   backed by the operation before releasing it. Avoid accessing the state
   after delivery.

## Pass properties and request stop

`get_env` preserves borrows. `env` looks up properties in declaration order.
Keep objects referenced through `std::ref` or `std::cref` alive through their
last query. `read_env` queries during start. `write_env` gives its properties
priority over forwarded ones. Its attributes can borrow the sender.

A missing stop query yields `never_stop_token`. For the in-place source
in `<flow/stop_token.hpp>` with `flow::core`, the winning `request_stop()` invokes callbacks
synchronously on the requesting thread. Observing stop does not wait for
those callbacks. Keep the source alive through polling and callback retirement.
Release locks that callbacks may acquire before requesting stop.

[Sender and receiver requirements](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#senders-receivers-and-operations) ·
[Environment queries](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#environments-and-inline-algorithms) ·
[Stop callbacks](https://github.com/moeryomenko/flow/blob/main/docs/api/stop_token.md#inplace_stop_callbackfn)
