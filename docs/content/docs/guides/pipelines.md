+++
title = "Compose a pipeline"
description = "Reuse two transformations and start a nested sender with let_value."
weight = 20
+++

Turn 19 into 42 in three steps. Group two steps into `adjust` so you
can apply them to another starting value. Use the `execution` component,
`flow::execution` and `<flow/execution.hpp>`.

## Choose a continuation

Use `then` to compute a value. Use `let_value` when your function
produces another operation that Flow should start.

<!-- source: examples/pipe.cpp -->

```cpp
#include <flow/execution.hpp>

#include <tuple>
#include <utility>

namespace ex = flow::execution;

int main() {
  auto adjust = ex::then([](int n) { return n + 1; }) |
                ex::then([](int n) { return n * 2; });
  auto work = ex::just(19) | adjust | ex::let_value([](int &n) {
                return ex::just(n) | ex::then([](int x) { return x + 2; });
              });
  auto result = ex::sync_wait(std::move(work));

  return result && std::get<0>(*result) == 42 ? 0 : 1;
}
```

| Stage | What the next stage receives |
| --- | --- |
| `just(19)` | The starting value 19 |
| First `then` in `adjust` | 20 after the increment |
| Second `then` in `adjust` | 40 after doubling |
| Sender returned by `let_value` | 42 after adding two |

This entire chain runs on the thread that calls `sync_wait`.
A nested sender can also schedule work on another resource.

{% <devlab.callout type="warning" title="Keep borrowed arguments local"> %}
`let_value` keeps the predecessor's value alive until the nested
operation completes. Here `just(n)` takes its own copy of the integer.
If you capture `n` by reference, finish using it before that completion.
{% </devlab.callout> %}

## Run the example

```sh
cmake --build build/quickstart --target flow-pipe-example
./build/quickstart/examples/flow-pipe-example
```

Expect a silent exit with status `0`. To run independent operations
on different threads, [join two operations](@/docs/guides/scheduling.md).

[Source](https://github.com/moeryomenko/flow/blob/main/examples/pipe.cpp) · [Execution API](@/docs/api/execution.md)
