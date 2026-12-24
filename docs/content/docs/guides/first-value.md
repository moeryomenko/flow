+++
title = "Read your first result"
description = "Build a lazy sender, run it on the calling thread and unpack the integer returned by sync_wait."
weight = 10
+++

Compute `(20 + 1) × 2` on the calling thread. The program exits silently
with status `0` when the result is 42.

Use `<flow/execution.hpp>` and link `flow::execution` from the
`execution` component. Follow the [quickstart](@/docs/get-started/quickstart.md)
to enable that component.

## Build the operation

<!-- source: examples/execution.cpp -->

```cpp
#include <flow/execution.hpp>

#include <tuple>
#include <utility>

int main() {
  namespace ex = flow::execution;

  auto increment = ex::then([](int v) noexcept { return v + 1; });
  auto twice = ex::then([](int v) noexcept { return 2 * v; });
  auto work = ex::just(20) | (increment | twice);
  auto result = flow::execution::sync_wait(std::move(work));

  return result && std::get<0>(*result) == 42 ? 0 : 1;
}
```

`just(20)` stores a starting value. The two `then` calls describe how to
transform it. The line that creates `work` leaves both functions uncalled.

`sync_wait` consumes the sender, connects it to a receiver and starts it.
Here both functions run inline before the wait returns. There is no need
to create a worker thread.

## Read the value

For this sender, the successful result is a `std::tuple<int>` inside a
`std::optional`. The tuple carries the arguments of a successful completion.
The expression `std::get<0>(*result)` reads the first one.

{% <devlab.callout type="tip" title="Check the optional first"> %}
A sender that can stop may leave the optional empty. The `&&` in the
example guards the dereference. An error reaching `sync_wait` throws
on the waiting thread.
{% </devlab.callout> %}

## Run the example

```sh
cmake --build build/quickstart --target flow-execution-example
./build/quickstart/examples/flow-execution-example
```

Try [composing a pipeline](@/docs/guides/pipelines.md) that starts
another sender midway through the calculation.

[Source](https://github.com/moeryomenko/flow/blob/main/examples/execution.cpp) · [Execution API](@/docs/api/execution.md)
