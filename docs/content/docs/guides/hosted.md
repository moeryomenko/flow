+++
title = "Shut down a hosted loop"
description = "Keep a scheduler's owner alive, wake the driver with finish and join its thread."
weight = 50
+++

Run a function on a dedicated thread, return 42 and let the program
exit cleanly. The hosted bindings use `<flow/execution/hosted.hpp>` and
`flow::execution_hosted` from the `execution_hosted` component.

## Connect stop to finish

<!-- source: examples/hosted.cpp -->

```cpp
#include <flow/execution/hosted.hpp>

#include <stop_token>
#include <thread>
#include <tuple>
#include <utility>

namespace ex = flow::execution;

int main() {
  ex::hosted_run_loop loop;
  std::jthread driver([&](std::stop_token stop) {
    std::stop_callback finish(stop, [&] { loop.finish(); });
    loop.run();
  });
  auto work = ex::schedule(loop.get_scheduler()) |
              ex::then([]() noexcept { return 42; });
  auto result = ex::sync_wait(std::move(work));

  return result && std::get<0>(*result) == 42 ? 0 : 1;
}
```

The scheduler returned by `loop.get_scheduler()` borrows the loop.
The driver calls `loop.run()` and waits for work. On successful scheduling,
the driver executes the lambda while the main thread waits for its result.

{% <devlab.callout type="warning" title="Wake the driver before joining"> %}
A thread waiting in `run()` needs a signal to finish. Calling
`driver.join()` without first arranging for `loop.finish()` can block
forever. Here the callback connects the driver's stop request to the loop.
{% </devlab.callout> %}

## Check the destruction order

- When `main` returns, the driver is still in scope and its loop is alive.
- The `std::jthread` destructor requests stop. The registered callback
  calls `finish()`, which allows the loop to drain and return.
- The destructor joins the driver before the loop is destroyed.

For more than one producer, arrange for all submitters to stop before the
driver retires. A borrowed scheduler cannot extend its owner's lifetime.

## Run the example

```sh
cmake --build build/quickstart --target flow-hosted-example
./build/quickstart/examples/flow-hosted-example
```

A silent exit with status `0` confirms that the value check passed
and the driver returned.

[Source](https://github.com/moeryomenko/flow/blob/main/examples/hosted.cpp) · [Execution API](@/docs/api/execution.md)
