+++
title = "Handle errors and stops"
description = "Recover a value in the pipeline or let sync_wait report an error or a stopped completion to the caller."
weight = 30
+++

Try four outcomes on the calling thread. Recover 42 from an error and a
stop, observe an empty result, then catch a thrown exception. Use
`<flow/execution.hpp>` and `flow::execution` from the `execution` component.

## Decide where to recover

| Event | In the pipeline | If it reaches `sync_wait` |
| --- | --- | --- |
| An error | `upon_error` receives the error and can return a replacement value | The waiting caller gets an exception |
| A stop | `upon_stopped` takes no arguments and can return a replacement value | The caller gets an empty optional |

{% <devlab.callout type="warning" title="Check the sender's possible outcomes"> %}
Ordinary `sync_wait` requires exactly one possible success signature.
`just_stopped()` by itself has none. Recover with `upon_stopped` first,
or use a sender like `reading` below that can deliver either a value or a stop.
{% </devlab.callout> %}

## Exercise the four outcomes

The small `reading` sender stores its receiver in the operation.
Only `start()` decides which outcome to send. Both branches complete
inline and leave the receiver untouched after delivery.

<!-- demo: errors -->

```cpp
#include <flow/execution.hpp>

#include <stdexcept>
#include <tuple>
#include <utility>

namespace ex = flow::execution;

struct reading {
  using sender_concept = ex::sender_tag;
  bool cancelled;

  template <class Self, class... Env>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int),
                                     ex::set_stopped_t()>{};
  }

  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    bool cancelled;
    R receiver;

    void start() & noexcept {
      if (cancelled) {
        ex::set_stopped(std::move(receiver));
      } else {
        ex::set_value(std::move(receiver), 42);
      }
    }
  };

  template <class R> auto connect(R receiver) const noexcept {
    return operation<R>{cancelled, std::move(receiver)};
  }
};

int main() {
  auto error =
      ex::just_error(41) | ex::upon_error([](int v) noexcept { return v + 1; });

  auto stop =
      ex::just_stopped() | ex::upon_stopped([]() noexcept { return 42; });

  auto a = ex::sync_wait(std::move(error));

  auto b = ex::sync_wait(std::move(stop));
  if (!a || !b || std::get<0>(*a) != 42 || std::get<0>(*b) != 42)
    return 1;

  if (ex::sync_wait(reading{true}).has_value())
    return 2;

  auto broken = ex::just() | ex::then([]() -> int {
                  throw std::runtime_error("sensor unavailable");
                });
  try {
    (void)ex::sync_wait(std::move(broken));
  } catch (const std::runtime_error &) {
    return 0;
  }

  return 3;
}
```

The exception in `then` travels through the error channel. The wait
rethrows it on the calling thread. Change `reading{true}` to
`reading{false}` to make the sender deliver a value and see the second
check return `2`.

## Run the example

After the [quickstart](@/docs/get-started/quickstart.md), run the three
standalone guide programs against the installed package.

```sh
CXX=g++ tools/docs/examples build/quickstart-prefix
```

The errors program should exit with status `0` after catching the exception.

[Source](https://github.com/moeryomenko/flow/blob/main/tools/docs/errors.cpp) · [Related tests](https://github.com/moeryomenko/flow/blob/main/tests/execution-v2/algorithms.cpp) · [Execution API](@/docs/api/execution.md)
