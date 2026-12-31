# CPU masks and bounded independent batches

Include `<flow/cpu/primitives.hpp>` in C++23. These experimental utilities in
`flow::cpu::simd` run synchronously on the calling thread. They use fixed storage,
allocate nothing and perform no synchronization internally. All functions
are `constexpr` and `noexcept`. Callables control their own side effects. No particular machine instruction is guaranteed. Calling the
utilities does not register a kernel, acquire admission, transfer ownership or
select a scheduler. There is no separate ABI guarantee for this experiment.

## Values and masks

`mask<W>` represents 1 to 64 lanes. The default value is empty. The explicit
unsigned 64-bit constructor clips high bits, and `bits()` returns the clipped
votes. Lane zero is the least significant bit. The mask supports equality,
intersection (`&`), union (`|`) and width-limited complement (`~`).
`prefix(n)` sets the first `min(n,W)` bits. `test(i)` is false for `i >= W`.
`rank(i)` counts set bits strictly below `i`, so `rank(W) == count()`.

`ballot(participants,votes)` collects true values from a
`std::array<bool,W>` in participating lanes. `votes_mask.any(participants)`
and `votes_mask.all(participants)` ignore votes outside the supplied set.
For an empty set the answers are false and true respectively. Omitting the
participants tests all W lanes.

Values are fixed arrays of arithmetic or enumeration elements. Supply ordinary
nonvolatile data. Omitted fill values use value initialization.

| Function | Result |
|---|---|
| `select(m,a,b)` | Value from `a` where `m` is set and from `b` elsewhere |
| `compress(m,values,fill)` | Selected values in increasing lane order followed by fill |
| `expand(m,dense,fill)` | First `m.count()` dense values placed into set lanes in order and fill elsewhere |
| `masked_load(m,source,fill)` | Read `source[i]` in requested lanes inside the span |
| `gather_checked(m,source,indices,fill)` | Read `source[indices[i]]` in requested lanes with a nonnegative in-range integral index |

Both reads return `read_result<T,W>` with `values` and a `valid` mask.
All other lanes contain fill and have a clear valid bit. No address is formed
from an invalid index. Repeated indices are allowed. The caller supplies a
live published span for the duration of the call and excludes conflicting
accesses. There is no implicit lease. Value objects can be read concurrently.
Serialize mutation and preserve inputs for the duration of each call.

## Ordered local reduction

`transform_reduce(active,values,initial,map,combine)` folds a fixed array
in increasing active lane order. Each update computes
`initial = combine(as_const(initial),map(values[i]))`. The update expression
must be nonthrowing and yield the accumulator type. Inactive lanes invoke
neither callable. An empty mask returns the initial value. Callers supply
bounded, valid operations, keep their state local, define arithmetic
semantics and exclude conflicting writes. For a multi-tile fold, pass the
previous result to the next tile. Parallel regrouping needs an explicit
associativity and ordering contract. There is no implicit reassociation.

## Independent batches

Construct `batch<W,Policy>{count}` to assign logical IDs in `[0,count)`.
Use a single owner and call `advance(rounds,step)` on the same object each
time. The callback has signature `mask<W>(batch<W,Policy>::group const&)
noexcept`. The group view expires at callback return. The callback owns its
application state separately, typically as one array per field retained
between calls. It must not reenter, replace or destroy the batch.

- `group.active` selects IDs to advance once. Ignore all other slots.
- `group.fresh` selects slots to initialize from `group.ids[i]` this round.
  It is a subset of active. The ID stays in its slot until completion.
- Return a mask of completed lanes. The batch ignores bits outside active.
  Write results by logical ID before returning completion. The output can have
  holes between rounds.
- `mode::fixed` (the default) starts a new group only after all members of
  the current group finish. `mode::refill` reuses vacant slots in increasing
  lane order at the start of the next round. Refilled slots cannot take part
  in an earlier group's collective. Keep membership fixed across phases that
  depend on the same participants.

`advance` returns true while at least one ID is unfinished or unassigned.
A zero budget only queries that condition. Each invocation performs at most
`rounds` callbacks and at most W lane updates per callback, including fresh
lanes. A callback returning an empty mask still consumes a round. The caller
must bound its own step, provide a finite termination policy and check for stop
at appropriate boundaries. A cancelled batch has no implicit rollback.
Copying a cursor duplicates progress only and does not copy external state
or grant a second writer permission. The same applies to a moved cursor.

The native differential test in `tests/cpu/amac-avx2.cpp` uses two independent
batches of eight lanes. Each advances one hop per turn, prefetches only valid
successors with work left and yields to the other batch by returning from
`advance(1,step)`. A prefetch gives no readiness notification. The test driver
runs to completion synchronously. The registered `probe_refill_u32` uses one such batch with demand loads only.
See [registered kernels](cpu.md) for its segment and publication contract.
