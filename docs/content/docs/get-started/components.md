+++
title = "Choose components"
description = "Match your headers to the CMake components installed with Flow."
weight = 30
+++

Choose the smallest set of components that covers the APIs you use. Enable optional features when building **Flow**. In the **application**, request the matching components from the installed package and link the imported targets.

For a sender pipeline that uses a memory resource, add this to a project with an existing `app` target.

```cmake
find_package(flow CONFIG REQUIRED COMPONENTS execution memory)
target_link_libraries(app PRIVATE flow::execution flow::memory)
```

## Execution

These components require `FLOW_ENABLE_EXECUTION=ON`. All rows use the C++ namespace `flow::execution`.

| Header | Component | Target | Availability |
| --- | --- | --- | --- |
| `<flow/execution.hpp>` | `execution` | `flow::execution` | Selected [profile](@/docs/compatibility/profiles.md) |
| `<flow/execution/hosted.hpp>` | `execution_hosted` | `flow::execution_hosted` | Hosted loop and pool |
| `<flow/execution/runtime.hpp>` | `execution_runtime` | `flow::execution_runtime` | Linux runtime below |
| `<flow/execution/memory.hpp>` | `execution` + `memory` | `flow::execution` + `flow::memory` | Resource queries |
| `<flow/execution/extensions.hpp>` | `execution` + `extensions` | `flow::execution` + `flow::extensions` | Project extensions |

For a binding with two components, request both and link both targets.

## Resources

The standard build provides these components independently of execution. Pinned vector registration requires Linux x86-64 and a supported GNU frontend. See [CPU placement](https://github.com/moeryomenko/flow/blob/main/docs/api/cpu.md#worker-placement-and-registration).

| Header | Component | Target | C++ namespace |
| --- | --- | --- | --- |
| `<flow/stop_token.hpp>` | `core` | `flow::core` | `flow` |
| `<flow/memory/region.hpp>` | `memory` | `flow::memory` | `flow::memory` |
| `<flow/memory.hpp>` | `memory` | `flow::memory` | `flow::memory` |
| `<flow/graph.hpp>` | `graph` | `flow::graph` | `flow::graph` |
| `<flow/io.hpp>` | `io` | `flow::io` | `flow::io` |
| `<flow/net.hpp>` | `io` | `flow::io` | `flow::net` |
| `<flow/cpu.hpp>` | `cpu` | `flow::cpu` | `flow::cpu` |
| `<flow/ext/queue.hpp>` | `extensions` | `flow::extensions` | `flow` |

`flow::core` propagates C++23, public include paths and the CMake Threads dependency. The `hosted` component supplies the worker backend, `flow::hosted`. For a public hosted loop, use [the hosted binding](@/docs/guides/hosted.md). For [policy-bearing bulk](https://github.com/moeryomenko/flow/blob/main/docs/api/bulk.md),
request `bulk` and link `flow::extensions`. Include `<flow/ext/bulk.hpp>`
for `flow::ext`. The producer switch `FLOW_ENABLE_BULK` defaults to `ON`.

## Optional providers

| Component and target | Header and namespace | Producer requirements |
| --- | --- | --- |
| `linux_uring` · `flow::linux_uring` | `<flow/linux_uring.hpp>` and `<flow/files.hpp>` · `flow::io` and `<flow/linux_uring/net.hpp>` · `flow::net` | Linux, `FLOW_BUILD_URING=ON`, exact `FLOW_LIBURING_VERSION` |
| `runtime` · `flow::runtime` | `<flow/runtime.hpp>` · `flow` and `<flow/provider.h>` · C ABI | Same provider on Linux x86-64 with supported GCC or Clang GNU drivers |
| `transport` · `flow::transport` | `<flow/transport.hpp>` · `flow::transport` | Linux, `FLOW_ENABLE_TRANSPORT=ON`, OpenSSL 3.0+ and c-ares 1.34.9+ |
| `try_schedule` · `flow::try_schedule` | `<flow/execution/try_schedule.hpp>` · `flow::execution` for the public binding | `FLOW_ENABLE_TRY_SCHEDULE=ON` on the [audited toolchain](https://github.com/moeryomenko/flow/blob/main/docs/api/try_schedule.md#tested-configuration), plus `execution` for this binding |

The last row requires C++26 and linking both `flow::execution` and `flow::try_schedule`. Provider consumers need the same dependency versions selected by the producer. See [runtime and I/O](@/docs/api/runtime.md) for the capabilities checked at startup.

## Inspect the installation

Insert this after `find_package` in the consumer and reconfigure.

```cmake
message(STATUS "Package directory = ${flow_DIR}")
message(STATUS "Features = ${flow_FEATURE_MANIFEST}")
message(STATUS "Toolchain = ${flow_TOOLCHAIN_MANIFEST}")
```

Open the two JSON files at those paths. In `features.json` check `targets`, `public_headers` and `execution.enabled`. In `toolchain.json` check how the producer was built. Read the string `FLOW_VERSION` or the integer macros `FLOW_VERSION_MAJOR`, `FLOW_VERSION_MINOR` and `FLOW_VERSION_PATCH` from `<flow/version.hpp>`. If a target is missing, [check the prefix and build options](@/docs/get-started/troubleshooting.md).
