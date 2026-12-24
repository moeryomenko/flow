+++
title = "Reuse scratch storage"
description = "Save a position in a caller-owned buffer and test when a scratch resource can rewind."
weight = 70
+++

Reserve a slice of a stack buffer, observe a rejected rewind and then
reclaim the slice safely. Include `<flow/memory/region.hpp>` and link
`flow::memory` from the `memory` component.

## Check the mark before reusing storage

Here one thread owns the buffer and performs all resource operations.
Declaring the buffer first keeps its storage alive until after the resource
is destroyed.

<!-- demo: memory -->

```cpp
#include <flow/memory/region.hpp>

#include <array>
#include <cstddef>

int main() {
  alignas(64) std::array<std::byte, 128> storage{};
  flow::memory::scratch_resource scratch(storage);
  auto mark = scratch.mark();

  auto *block = scratch.try_allocate(16, 8);
  if (!block)
    return 1;

  const bool early = scratch.rewind(mark);

  scratch.deallocate(block, 16, 8);
  if (early || !scratch.rewind(mark))
    return 2;

  return scratch.rewind(mark) ? 3 : 0;
}
```

| Attempt | Expected result | Why |
| --- | --- | --- |
| While `block` is live | `false` | An outstanding allocation prevents reclamation |
| After `deallocate` | `true` | The resource can move its cursor back to the mark |
| Again with the same mark | `false` | A successful rewind invalidates earlier marks |

{% <devlab.callout type="warning" title="Finish all uses first"> %}
Destroy any object in the slice and release every reference before calling
`deallocate`. Match the size and alignment of the allocation. Even a live
allocation made before the mark prevents a rewind.
{% </devlab.callout> %}

## Run the example

Use the prefix from the [quickstart](@/docs/get-started/quickstart.md)
to run all three standalone guide programs.

```sh
CXX=g++ tools/docs/examples build/quickstart-prefix
```

The memory program exits with status `0` when all three checks agree.
For work that can outlive the caller, read about the dependency tokens
of `flow_resource` before sharing a region with callbacks.

[Source](https://github.com/moeryomenko/flow/blob/main/tools/docs/memory.cpp) · [Related tests](https://github.com/moeryomenko/flow/blob/main/tests/memory/region.cpp) · [Memory API](@/docs/api/memory.md)
