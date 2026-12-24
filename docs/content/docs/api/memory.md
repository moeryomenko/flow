+++
title = "Memory"
description = "Track ownership, borrow storage safely and decide when to reclaim it."
weight = 30
+++

Include `<flow/memory.hpp>` for root accounts and arenas. Link `flow::memory`. The resource types live in `flow::memory`.

## Choose a storage model

| Need | Use | What keeps storage busy? |
| --- | --- | --- |
| Short-lived objects in a fixed buffer | [Region resources](https://github.com/moeryomenko/flow/blob/main/docs/memory-regions.md) | Outstanding allocations and retained flow dependencies |
| Construct objects through an existing allocator | [Typed object pool](https://github.com/moeryomenko/flow/blob/main/docs/api/object-pool.md) | Live objects the caller still owns |
| Account for a reusable unit | [Root accounts and leases](https://github.com/moeryomenko/flow/blob/main/docs/api/memory-account.md) | Reservations and retained leases |
| Share prepared storage across stages | [Arenas](https://github.com/moeryomenko/flow/blob/main/docs/api/arena.md) and [vector buffers](https://github.com/moeryomenko/flow/blob/main/docs/memory-vector.md) | Every lease, including copies and slices |

## Reserve and release capacity

Configure a `root_account` once with exclusive access. Keep the root, slots
and backing stationary until the last obligation ends. `try_reserve`
takes matching nonempty request and output spans. The batch succeeds
atomically or leaves outputs and charges unchanged. It neither allocates
nor waits for capacity. Materializing a reservation moves its charge from
reserved to retained. Resetting an unmaterialized reservation releases it.

Prepare arenas before admission. `arena::requirements` reports size and
alignment without acquiring storage. Keep the domain and backend alive
through reclamation. A stale generation, a closed arena or contention
can reject a reservation. Copies and slices of a vector lease keep the
whole buffer unavailable for reuse. See [admission](https://github.com/moeryomenko/flow/blob/main/docs/api/memory-account.md#admission-and-settlement)
and [arena detachment](https://github.com/moeryomenko/flow/blob/main/docs/api/arena.md#admission-detachment-and-reclamation).

## Allocate objects

Use `<flow/memory/resource.hpp>` with `flow::memory`. A resource's
`try_allocate` returns null on failure. `allocate` throws `std::bad_alloc`.
Return successful allocations with their original size and alignment to an
equal resource. Check the concrete implementation's concurrency guarantees.

An object pool borrows the resource. `try_create` returns null on allocation
failure and releases storage before propagating a constructor exception.
Destroy each live object once. Destruction may block in the object or resource.
Synchronize access to each object and keep the backing alive through its
last use.

## Rewind safely

[Try a failed and a successful rewind](@/docs/guides/memory.md). The region owner serializes allocation, deallocation, retention and reset. Destroy objects and release each allocation once. For `flow_resource`, retain a dependency for each operation, cancellation handler, callback and external reference until its final access to storage. Tokens can be released on a different thread.

{% <devlab.callout type="warning" title="A mark does not shorten a lifetime"> %}
Even an allocation made before the mark can block `rewind`. A failed rewind preserves the current state. A successful rewind invalidates every earlier mark for that region.
{% </devlab.callout> %}

## Bind an execution resource

Include `<flow/execution/memory.hpp>` and link both `flow::execution` and `flow::memory`. Use `with_memory_resource` to override the resource in an environment. A retained allocator keeps a shared reference to its resource. Continue to honor the lifetime of any caller-owned backing storage. See [execution bindings](https://github.com/moeryomenko/flow/blob/main/docs/api/memory-execution.md) and the [resource interface](https://github.com/moeryomenko/flow/blob/main/docs/api/memory-resource.md).

## Implementation and cache limits

A [cache budget](https://github.com/moeryomenko/flow/blob/main/docs/memory/cache-budget.md) bounds reusable capacity. Live objects, metadata and retained extents also contribute to memory use. For implementation details, read [worker ownership](https://github.com/moeryomenko/flow/blob/main/docs/memory/worker-resource.md) and [remote free synchronization](https://github.com/moeryomenko/flow/blob/main/docs/memory/memory_ordering.md).

## Experimental capacity control

The [adaptive controller](https://github.com/moeryomenko/flow/blob/main/docs/memory/capacity-controller.md) requires explicit selection through `<flow/memory/adaptive.hpp>`. Construction
can allocate and throw. Copy the resource handles to keep their backing
alive independently. The worker span borrows the controller. Retain the
controller while adaptive changes are needed.
