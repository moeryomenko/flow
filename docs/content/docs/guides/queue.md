+++
title = "Handle a full queue"
description = "Detect a full bounded queue without blocking, close it and read the items that remain."
weight = 60
+++

Limit a FIFO to two items. A third insertion should report `full`.
Close the queue, then retrieve the first two items in order. Include
`<flow/ext/queue.hpp>` and link the `extensions` component's
`flow::extensions` target.

## Choose a full-queue policy

This single-threaded producer gives up on item 30 when both slots are
occupied. The producer owns the queue and later acts as its only consumer.

<!-- demo: queue -->

```cpp
#include <flow/ext/queue.hpp>

int main() try {
  using flow::queue_status;

  flow::bounded_queue<int> queue(2);
  const auto first = queue.try_push(10);
  const auto second = queue.try_push(20);
  const auto third = queue.try_push(30);
  queue.close();

  if (first != queue_status::success || second != queue_status::success ||
      third != queue_status::full)
    return 1;

  if (queue.try_push(40) != queue_status::closed)
    return 2;

  auto a = queue.try_pop();

  auto b = queue.try_pop();
  if (!a || !b || *a != 10 || *b != 20)
    return 3;

  auto end = queue.try_pop();

  return !end && end.error() == queue_status::closed ? 0 : 4;
} catch (...) {
  return 5;
}
```

Closing the queue prevents future insertions. Existing items remain
available until the last consumer drains them. Here `try_pop` returns an
expected value, so check the result before reading either the item or its error.

{% <devlab.callout type="warning" title="Leave room for the consumer to run"> %}
A blocking `push` on a full queue can park the only thread that could
free a slot. Use `try_push` and decide whether to defer or drop the item.
With concurrent users, also handle `busy` and `busy_async` separately from `full`.
{% </devlab.callout> %}

## Run the example

Use the prefix from the [quickstart](@/docs/get-started/quickstart.md)
to run all three standalone guide programs.

```sh
CXX=g++ tools/docs/examples build/quickstart-prefix
```

The queue program should exit with status `0`. An exception during setup
or use returns `5`. If you add asynchronous operations, keep the queue
alive until their callbacks have finished.
Closing alone does not wait for delivery.

[Source](https://github.com/moeryomenko/flow/blob/main/tools/docs/queue.cpp) · [Related tests](https://github.com/moeryomenko/flow/blob/main/tests/consumer/queue.cpp) · [Queue contract](https://github.com/moeryomenko/flow/blob/main/docs/api/queue.md) · [Execution API](@/docs/api/execution.md)
