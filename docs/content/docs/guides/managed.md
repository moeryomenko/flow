+++
title = "Submit a managed flow"
description = "Start the Linux runtime, distinguish a rejected plan from a failed stage, and drain the runtime before releasing its storage."
weight = 80
+++

Submit a one-node graph twice and check that each accepted run has a
distinct identity. Then exercise both rejection and failure. This guide
uses Linux x86-64, a supported GCC or Clang toolchain and a working
`io_uring` provider.

Use `<flow/runtime.hpp>` and `<flow/execution/runtime.hpp>` with
`flow::execution_runtime` from the `execution_runtime` component.
The graph types live in `flow::graph` and the sender factory is
`flow::execution::submit_flow`.

## Build with the native provider

Use a separate build directory so the [quickstart](@/docs/get-started/quickstart.md)
keeps its existing settings. Check the version that `pkg-config` sees.
Flow expects the exact installed liburing major and minor version.

```sh
pkg-config --modversion liburing
cmake --preset gcc -B build/managed -DBUILD_TESTING=OFF \
  -DFLOW_ENABLE_EXECUTION=ON -DFLOW_EXECUTION_PROFILE=portable \
  -DFLOW_BUILD_URING=ON \
  -DFLOW_LIBURING_VERSION="$(pkg-config --modversion liburing)"
cmake --build build/managed --target flow-managed-example
./build/managed/examples/flow-managed-example
```

| Exit code | Meaning |
| --- | --- |
| `0` | All expected submissions, error checks and shutdown steps succeeded |
| `1` | Setup, a check or teardown failed |
| `77` | The example skipped execution because native I/O was unavailable or denied |

{% <devlab.callout type="info" title="A successful build does not prove runtime support"> %}
The runtime probes the running kernel even for this control-only graph.
For status `77`, check the host's ring capabilities and the container's
system call policy. Record the run as skipped.
{% </devlab.callout> %}

## Follow the submissions

1. `runtime_requirements` computes the size and alignment needed for
   the execution buffer. `make_runtime` starts three agents in
   `runtime_owned` mode.
2. The control task runs on the coordinator. A successful report
   identifies the first submission. `let_value` starts the second.
3. Changing `outcome` to `failed` makes the next accepted task fail.
   The receiver gets a `runtime_flow_failure` with a report.
4. Removing the stage binding makes the plan invalid. Admission rejects
   it with a `flow_error` before a node runs.

{% <devlab.callout type="warning" title="Keep the submission records alive"> %}
The submission view borrows its arrays. Keep them valid until native
submission returns and retain the callback's context through completion.
The example keeps the records in `run` across the waits.
{% </devlab.callout> %}

## Shut down from the caller

Request `shutdown_mode::drain` to close admission and let accepted work
finish. Call `join()` from the external thread. The example releases
the runtime owner before its backing buffer, then finishes the reclamation
domain. This order also applies when a wait throws.

## Complete example

{% raw %}
<!-- source: examples/managed.cpp -->

```cpp
#include <flow/runtime.hpp>
#include <flow/execution/runtime.hpp>

#include <array>
#include <cerrno>
#include <cstdlib>
#include <memory>
#include <sched.h>
#include <tuple>
#include <utility>

namespace sf = flow;
namespace ex = flow::execution;
namespace fl = sf::graph;

struct recover {
  bool accepted;
  bool operator()(fl::flow_error e) const noexcept {
    return !accepted && e == fl::flow_error::invalid_description;
  }
  bool operator()(sf::runtime_flow_failure failure) const noexcept {
    return accepted && failure.kind == sf::runtime_flow_failure_kind::failed &&
           failure.report.nodes().front().outcome == fl::outcome::failed;
  }
};

bool run(sf::runtime &rt) {
  // These tasks need no files or buffer bindings. All records outlive the wait.
  const std::array nodes{fl::node{{fl::domain::control, 0, 0}, {}}};

  fl::outcome outcome = fl::outcome::success;
  const std::array<sf::runtime_stage, 1> stages{sf::runtime_task_stage{
      &outcome, [](void *p, fl::node_id, fl::stage const &) noexcept {
        return *static_cast<fl::outcome *>(p);
      }}};
  const sf::runtime_flow_submission_view view{{nodes, {}, {}, {}}, stages};

  fl::flow_handle first;
  auto chain = ex::submit_flow(rt, view) |
               ex::let_value([&](sf::runtime_flow_report &report) {
                 first = report.identity;
                 return ex::submit_flow(rt, view);
               }) |
               ex::then([&](sf::runtime_flow_report report) {
                 return report.identity != first;
               });

  auto success = ex::sync_wait(std::move(chain));
  if (!success || !std::get<0>(*success))
    return false;
  // Exercise both error channels. Normalize to one value type before waiting.
  auto expect_error = [&](sf::runtime_flow_submission_view request) {
    auto result = ex::sync_wait(
        ex::submit_flow(rt, request) |
        ex::then([](sf::runtime_flow_report) noexcept { return false; }) |
        ex::upon_error(recover{!request.stages.empty()}));

    return result && std::get<0>(*result);
  };

  outcome = fl::outcome::failed;

  auto invalid = view;

  invalid.stages = {};

  return expect_error(view) && expect_error(invalid);
}

int start_and_run(sf::memory::root_account &root,
                  sf::memory::reclamation_domain &reclamation) {
  sf::runtime_control control;
  sf::runtime_config config{
      .agent_mode = sf::runtime_agent_mode::runtime_owned,
      .cpu = ::sched_getcpu(),
      .authorized_threads = 3,
      .storage = {.account = &root, .reclamation = &reclamation},
      .control = &control};

  auto layout = sf::runtime_requirements(config);
  if (!layout)
    return 1;

  void *data{};
  if (::posix_memalign(&data, layout->alignment, layout->bytes))
    return 1;

  std::unique_ptr<void, decltype(&std::free)> backing{data, &std::free};
  config.backing = {static_cast<std::byte *>(data), layout->bytes};

  auto owner = sf::make_runtime(config);
  if (!owner) {
    auto e = owner.error();
    return e.field == sf::runtime_field::native_io &&
                   (e.cause == sf::initialization_failure::unsupported ||
                    e.native_status == EPERM || e.native_status == EACCES ||
                    e.native_status == ENOSYS || e.native_status == EOPNOTSUPP)
               ? 77
               : 1;
  }
  bool ok = false;
#ifdef __cpp_exceptions
  try {
    ok = run(**owner);
  } catch (...) {
    // Still drain and join before releasing the runtime backing.
  }
#else
  ok = run(**owner);
#endif
  (*owner)->request_shutdown(sf::shutdown_mode::drain);
  auto joined = (*owner)->join();
  owner = std::unexpected(sf::initialization_error{});

  return joined == sf::runtime_join::joined && ok ? 0 : 1;
}

int main() {
  sf::memory::root_account root;

  sf::memory::reclamation_domain reclamation;
  if (!root.configure(64, 64, 1) || !reclamation.start({0, 1}))
    return 1;

  const int status = start_and_run(root, reclamation);

  return reclamation.finish() ? status : 1;
}
```
{% endraw %}

[Source](https://github.com/moeryomenko/flow/blob/main/examples/managed.cpp) · [Runtime API](@/docs/api/runtime.md)
