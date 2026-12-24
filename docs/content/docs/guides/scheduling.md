+++
title = "Join two operations"
description = "Start work on two different loops, join the values and choose which loop performs the addition."
weight = 40
+++

Start two operations on separate threads. Collect their values in
input order, then add 20 and 22 on the left loop. Use the `execution`
component, `flow::execution` and `<flow/execution.hpp>`.

## Start the drivers

{% <devlab.callout type="warning" title="Who drives the loops?"> %}
`when_all` joins the results. The two `std::jthread` objects run the loops.
If neither loop runs, the scheduled work stays queued and `sync_wait`
can block indefinitely. Start both drivers before waiting.
{% </devlab.callout> %}

<!-- source: examples/scheduling.cpp -->

```cpp
#include <flow/execution.hpp>

#include <functional>
#include <stop_token>
#include <thread>
#include <tuple>
#include <utility>

namespace ex = flow::execution;

int main() {
  // The threads drive the loops. when_all only joins the results.
  ex::run_loop left, right;

  auto drive = [](std::stop_token stop, ex::run_loop &loop) {
    std::stop_callback finish(stop, [&] { loop.finish(); });

    loop.run();
  };
  std::jthread a(drive, std::ref(left));
  std::jthread b(drive, std::ref(right));
  auto work = ex::when_all(ex::starts_on(left.get_scheduler(), ex::just(20)),
                           ex::starts_on(right.get_scheduler(), ex::just(22))) |
              ex::continues_on(left.get_scheduler()) |
              ex::then([](int x, int y) { return x + y; });
  auto result = ex::sync_wait(std::move(work));

  return result && std::get<0>(*result) == 42 ? 0 : 1;
}
```

## Follow the work

1. Each `starts_on` schedules one child on its own loop.
2. `when_all` waits for both children. Even if the right loop finishes
   first, the successful values arrive as `20, 22`.
3. `continues_on` transfers the result to the left loop. That loop's
   driver runs the `then` function.
4. The main thread receives 42. Each `std::jthread` destructor requests
   stop and joins its thread. The stop callbacks call `finish()` so
   the drivers can leave `run()`.

Both loops are declared before the threads. This keeps them alive through
the final callbacks and joins. See [shutting down a hosted loop](@/docs/guides/hosted.md)
for a closer look at that lifetime pattern.

## Run the example

```sh
cmake --build build/quickstart --target flow-scheduling-example
./build/quickstart/examples/flow-scheduling-example
```

The program exits with status `0` on success. Its result is independent of
which child completes first.

[Source](https://github.com/moeryomenko/flow/blob/main/examples/scheduling.cpp) · [Execution API](@/docs/api/execution.md)
