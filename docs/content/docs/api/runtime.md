+++
title = "Runtime and I/O"
description = "Separate portable I/O values, Linux services and managed graph submission."
weight = 20
+++

## Select a resource

| Task | Component | Contract |
| --- | --- | --- |
| Describe endpoints, requests and results | `io` | [Portable I/O values](https://github.com/moeryomenko/flow/blob/main/docs/api/io.md) |
| Read, write or synchronize a file | `linux_uring` | [File operations](https://github.com/moeryomenko/flow/blob/main/docs/api/files.md) |
| Run a socket service | `linux_uring` | [Socket operations](https://github.com/moeryomenko/flow/blob/main/docs/api/net.md) |
| Receive TCP data on an authorized hardware queue | `linux_uring` | [Hardware receive](https://github.com/moeryomenko/flow/blob/main/docs/api/hardware-receive.md) |
| Establish an authenticated connection | `transport` | [Transport services](https://github.com/moeryomenko/flow/blob/main/docs/api/transport.md) |
| Check a plan and manage its ready nodes | `graph` | [Graph frontiers](https://github.com/moeryomenko/flow/blob/main/docs/api/flow.md) |
| Run an accepted plan and coordinate shutdown | `runtime` | [Managed Linux runtime](https://github.com/moeryomenko/flow/blob/main/docs/api/runtime.md) |

The portable `io` component works without liburing. For graph planning,
use `<flow/graph.hpp>` and `flow::graph`. A `description` is a DAG with
indexed nodes, routes and access ranges. Keep borrowed leases alive through
admission. A successful transfer empties the source and retains the lease
until retirement. See [graph storage](https://github.com/moeryomenko/flow/blob/main/docs/api/flow.md#plan-and-storage).

The Linux transport provider uses nonblocking sockets, OpenSSL and c-ares independently of the managed runtime. For native provider flags and dependencies, see [components](@/docs/get-started/components.md).

## Configure the runtime

Use `<flow/runtime.hpp>` and `flow::runtime` on Linux x86-64 with
a supported GCC or Clang GNU driver. Enable `FLOW_BUILD_URING` and
set `FLOW_LIBURING_VERSION` to the exact installed major and minor.
Leave both kernel strings empty for capability checks or supply both for
an exact match. There is no fallback to another provider.

`runtime_requirements(config)` validates the agent and provider choices
without acquiring resources. Allocate its execution span and a distinct
typed `runtime_control` using the installed ABI. Bind the configured
root account and started reclamation domain. For `transform_file`, prepare
two distinct arenas. Keep these records and their backing alive through
teardown. Follow the [setup contract](https://github.com/moeryomenko/flow/blob/main/docs/api/runtime.md#checked-setup-and-ownership)
and [CPU placement limits](https://github.com/moeryomenko/flow/blob/main/docs/api/runtime.md#cpu-placement).

## Drive a file context

For direct reads and writes with IOPOLL, check the [polling profiles](https://github.com/moeryomenko/flow/blob/main/docs/api/files.md#polling-profiles) and the [local NVMe VM harness](https://github.com/moeryomenko/flow/blob/main/tests/io/iopoll-vm/README.md).

On the thread that starts `flow::io::linux_uring::file_context`, adopt the file and call `poll()` until all started operations finish. One poll can enter the kernel and deliver receivers. Avoid reentering the poll from a receiver. Release handles, senders and operation states before destroying the context on its owner thread. Destruction may block while the ring retires outstanding work.

{% <devlab.callout type="info" title="Check the running kernel"> %}
Startup checks the active ring, its opcodes and wakeup progress. The same binary can run on a host and fail to start inside a restricted container. Keep the native error when [diagnosing startup](@/docs/get-started/troubleshooting.md).
{% </devlab.callout> %}

## Own sockets and connections

`flow::net::linux_uring_context::start_with_capabilities()` checks the
linked liburing and ring features. It can allocate and start management
and callback retirement threads. Handle the returned context or
`std::error_code`. Follow the [socket close protocol](https://github.com/moeryomenko/flow/blob/main/docs/api/net.md#cancellation-and-close)
before releasing buffers. For hardware receive, authorize an exclusive
queue and descriptor. A successful attach transfers ownership. A failed
attach leaves the descriptor with the caller but consumes the service's
one attempt.

For authenticated transport, `preconnection::make` snapshots the selectors
and security settings. Use the exact OpenSSL and c-ares versions in the
manifest. See [transport preparation](https://github.com/moeryomenko/flow/blob/main/docs/api/transport.md#preparation-and-progress).

## Submit a managed flow

[Run the managed example](@/docs/guides/managed.md) with `flow::execution_runtime`. The graph types live in `flow::graph`. The submission algorithm is `flow::execution::submit_flow`.

1. Prepare node descriptions, stages and storage. Keep the submission view valid through the return of native submission, including inline completions.
2. Handle admission rejection separately from an accepted flow's report. A rejected transfer stays with the caller. Cancellation after admission can follow committed effects.
3. Request drain and call `join()` from an external management thread. In caller-driven mode, the startup thread must continue driving each lane until it reports retirement. A required agent gets `would_deadlock` from `join()`. Keep backing storage alive through teardown. Reports and leases have their own [retention rules](@/docs/api/memory.md).

## Diagnose and stop

Use [runtime observability](https://github.com/moeryomenko/flow/blob/main/docs/api/runtime.md#managed-runtime-observability)
to distinguish admission from progress. Check [startup errors](@/docs/get-started/troubleshooting.md)
before submitting work. A call to `request_shutdown(drain)` seals root
publication and wakes the I/O owner. Cancel can escalate drain. It requests
cooperative stop while committed operations retain their effect and retirement
rules. A callback or native request can delay shutdown.

`when_quiescent()` reports execution quiescence. It does not establish
thread joining or arena reclamation. Request shutdown before calling
`join()`. See the [shutdown boundary](https://github.com/moeryomenko/flow/blob/main/docs/api/runtime.md#shutdown-boundary).

## Register CPU work

Use `<flow/cpu.hpp>` with `flow::cpu`. Pinned vector registration
requires Linux x86-64 and a supported GNU frontend. Pool setup checks each
worker's capabilities and intersects the results. The portable pool still
schedules work but cannot register ISA-specific kernels.

For a managed C provider, keep the module open and serialize
`register_task(query)` on its `provider_control`. An unsupported version
or invalid manifest leaves the empty control available to retry. Keep it
alive through all references and follow the [retirement protocol](https://github.com/moeryomenko/flow/blob/main/docs/api/provider.md#setup-submission-and-retirement).

## Check resource contracts

Check the [borrowing rules](https://github.com/moeryomenko/flow/blob/main/docs/api/runtime.md#borrowing-and-transfer) before sharing buffers. For specialized work, see [registered CPU kernels](https://github.com/moeryomenko/flow/blob/main/docs/api/cpu.md), the [task provider C ABI](https://github.com/moeryomenko/flow/blob/main/docs/api/provider.md) and the optional [Clang recipe analyzer](https://github.com/moeryomenko/flow/blob/main/docs/compiler.md).
