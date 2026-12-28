+++
title = "Migrate from Sched-Flow"
description = "Update an installed consumer with the new resource namespaces."
weight = 10
+++

Build Flow into a **fresh prefix** and configure the application in a new build directory. This keeps old headers and cached package paths out of the result. For sender/receiver code, enable `FLOW_ENABLE_EXECUTION=ON` when [building Flow](@/docs/get-started/quickstart.md).

## Update the package

| Previous spelling | Use now |
| --- | --- |
| `find_package(sched-flow CONFIG REQUIRED)` | `find_package(flow CONFIG REQUIRED)` |
| CMake targets under `sched_flow::` | Imported targets under `flow::` |
| `sched-flow_DIR` | `flow_DIR` pointing to the directory containing `flow-config.cmake` |
| `<sched-flow/…>` | `<flow/…>` |
| `sched_flow::memory`, `sched_flow::io`, `sched_flow::net` | `flow::memory`, `flow::io`, `flow::net` |
| `<flow/flow.hpp>`, `flow::flow`, `sched_flow::flow` | `<flow/graph.hpp>`, `flow::graph` |

{% <devlab.callout type="warning" title="Update graph names explicitly"> %}
Replace the old graph component and target with `graph` and `flow::graph`. Include `<flow/graph.hpp>` and use `flow::graph` in C++. Change the `SCHED_FLOW_` prefix to `FLOW_` in options, macros and environment variables.
{% </devlab.callout> %}

## Port sender code

- Link `flow::execution` and include `<flow/execution.hpp>`. Replace `sched_flow::execution` and `sched_flow::v2::execution` with `flow::execution`. Rename any global alias that already occupies `flow`.
- Move the two wait calls to `flow::execution::sync_wait` and `flow::execution::sync_wait_with_variant`. Use `just()` for an empty success. The fan-in adaptors require at least one child.
- Replace old marker types with `sender_tag`, `receiver_tag` and `operation_state_tag`. Update customizations and the declarations they depend on together.
- Use `flow::io` and `flow::net` for file and socket factories. Pass the resulting sender to a public execution algorithm. See the [runtime reference](@/docs/api/runtime.md).

## Rebuild handoff users

`deliver_on_preserving` now uses the receiver allocator when supplied.
Expect one hosted allocation at connection. Checked caller storage must
remain available until the last retained error retires. Keep borrowed allocator
storage alive across threads until retained errors are destroyed.
The move-only `delivery_error` layout changed. Rebuild all participants
including plugins before exchanging envelopes.

## Reentrant permit returns

A nested release or close can return before its queued receiver runs.
Keep borrowed objects alive through completion. Do not block a receiver
waiting for another callback in the same drain.

## Rebuild and verify

Rebuild every consumer and plugin against the same [profile](@/docs/compatibility/profiles.md). Install the matching shared registry, run the [first-value example](@/docs/guides/first-value.md) and check [the installed manifests](@/docs/get-started/components.md). The provider manifest keeps its v1 layout and callbacks. Export and look up `flow_task_provider_query_v1` using `FLOW_TASK_PROVIDER_QUERY_V1_SYMBOL`. The registry exports `flow_execution_register_profile`. Recompile code that exchanges C++ objects across binary boundaries.

For old wait headers, move from `<flow/sync_wait.hpp>` or
`<flow/v2/execution.hpp>` to `<flow/execution.hpp>`. Replace the old
typed signature query with static consteval
`get_completion_signatures<Self, Env...>()`.

See the [full migration table](https://github.com/moeryomenko/flow/blob/main/docs/api/execution.md) for scopes, schedulers and checked storage. The historical notes below that table describe the retired interface.
