# Native development pressure workloads

Build against the installed Linux `flow::runtime` package. Cancellation
and shutdown require working io_uring. Choose a CPU permitted by the process
affinity mask.

```sh
cmake -S benchmarks/pressure-workloads -B build/pressure -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$PWD/prefix"
cmake --build build/pressure
```

Run `flow-pressure CPU [POLICY]` with the native input on standard input.
The whitespace-separated header gives mode, cutoff, seal time, timeout
control, observer control and row count. The modes are `cancel`, `memory`
and `shutdown`. Each row gives the ID, planned offset, kind, argument,
planned stop and pattern. The [input parser](main.cpp) validates the
mode-specific bounds. The fixture emits JSON on standard output.

## Fixtures and controls

- **`cancel`**: Nine 20 ms frames, three of each phase in seeded order.
  The ledger fixes the target and background offer offsets, stop jitter
  and FILE payload byte. The caller-driven runtime restricts the child
  process to the selected CPU. Each target attempts a real 64-byte
  positional write to a private, pre-sized memfd. Idle means the token
  was stopped before any managed slot was owned. Queued means the runtime
  accepted the flow and owned its slot but the driver had not started the
  FILE path. Committed means the driver saw the SQ commitment and held the
  target's device permit; there was no observed target CQE until after the
  request. The kernel may have written before the request. The report
  separates the request timestamp, target CQE, native callback retirement,
  FLOW release, delivery, and final payload return. Reads through an
  independently owned duplicate verify observed prefix bytes against the
  reported effect and descriptor cleanup. The managed interface does not
  expose a separate cancel-command acknowledgement. A successful target
  write racing stop is an effect, even when cancellation was requested.
  Background CPU offers retain their original offsets; the single live
  managed slot can reject them. `--cutoff-ns 6000000` with seed 2021
  censors the first committed target, which settles after cutoff.
- **`memory`**: Eight independent 512 KiB reuse units in one private
  4 MiB mapping, with a fixed 3 MiB root charge cap. The ramp holds up to
  six real leases, rejects two extra demands, returns two units, accepts
  the two earlier rejects as new offers, then returns all units. Successful
  materialization touches every page. Return checks that the unit is idle
  before discarding its pages; even on cutoff, all leases are returned
  before unmap. `mapped_bytes` is the exact tracked extent; resident bytes
  are an independent `mincore` sample. Process RSS is sampled from
  `smaps_rollup`; the incremental peak is relative to the first sample.
  Fault counters are process totals, reclaim/compaction stalls are host-wide
  read-only context, and PMU counters are sampler-thread totals with
  enabled/running/scaled values. The LLC fill estimate uses scaled LLC
  misses and cache-line size; it is not measured DRAM traffic. Unavailable
  observations are JSON `null`. `--no-observers` tests that path explicitly
  and still measures exact charge and allocated extent.
- **`shutdown`**: A separate producer makes 24 offers at fixed 3 ms
  offsets while the coordinator seals the runtime in drain mode.
  `--seal-ns` selects 12000000, 21000000 (default), or 30000000.
  Offers are `pre` if the decision returned before the seal call,
  `post` if admission began after the seal returned, or `overlap` if
  their interval intersects that seal call. The actual `roots_sealed`
  rejection code is retained. The bounded callback hold exercises a
  real application obligation, with the held lease and runtime backing
  live across the seal. `--timeout-control` waits 5 ms without releasing
  the callback, then records an incomplete shutdown snapshot before
  releasing it. Both paths wait at most another 500 ms for the
  `when_quiescent` observer; the subprocess backstop also bounds native
  join. Join is distinct from quiescence. The independently held arena
  remains charged after runtime join and is reclaimed only after its
  lease returns on the maintenance path.

There are no install targets. The fixtures do not change cgroup settings,
request elevated permissions, or induce host-wide memory pressure.
