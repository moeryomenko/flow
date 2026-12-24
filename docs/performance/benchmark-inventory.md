# Performance benchmark audit

> Historical record: the experiments and tooling described below are no
> longer current procedures. See the [benchmark guide](../../benchmarks/README.md) for current use.

Audited revision `2bc7a70bd19fcd71bb6db39c2439f7f47854be6c` on
`main` with a clean index and worktree before this document. The checked-in
GCC and Clang presets use Ninja, Release, and CTest. The format preset adds
native io_uring compile contexts with liburing 2.15. The CMake toolchain
probe requires C++23, standard-library identification, exceptions and RTTI
in the producer. The repository has separate installed-package fixtures
and source-private native development fixtures.

## Inventory and coverage

“Development” denotes runnable code or replay infrastructure. It carries
no release qualification by itself.

The tracked benchmark inventory was enumerated across every directory.
The complete path list is retained locally under
`.agent/tasks/sched-flow-9kt/benchmark-files.txt`.

## Phase A gaps and reuse

- **PERF-002.** Existing CPU placement reads effective affinity and sysfs
  sibling topology. The local memory comparison records affinity, sibling
  strings, governors, THP, RAM, thermal readings and build hashes. Reuse
  these conventions. Add one reusable schema for effective cgroup mounts
  and ancestor constraints, sparse CPU sets, cache-sharing domains,
  clock sources, ISA and kernel capabilities, and separately observed
  PMU advertisement versus access. Keep affinity scope visible.
- **PERF-001.** `src/runtime/metrics/hardware.cpp` uses native
  `perf_event_open` and records enabled/running durations for cycles,
  cache and LLC metrics. Runtime traces and allocator counters remain
  existing sources. The saturated capture adapter wraps `perf stat`
  with a raw CSV sidecar. Unify benchmark collection and adapter
  status handling. Missing capabilities include general event discovery,
  permission reasons, comparable normalization and overhead evidence,
  `perf record`, IBS, scheduler traces, optional eBPF artifact intake,
  and reusable process/cgroup/PSI snapshots. Existing successor SMT
  scheduler-event evidence readers can consume eligible raw traces.
- **PERF-017.** Reuse adapter identity, workload ledgers, paired scorer,
  successor receipts and custody interfaces. Bind capabilities and
  telemetry through a versioned research extension or sidecar. Assign
  explicit mode and qualification status. A diagnostic capture does
  not enter the release scorer by default. Keep calibration and
  evaluation membership disjoint and thresholds frozen before results.
  Use an OS-locked, host-shared lease outside per-worktree paths. Record
  same-host namespace and lock visibility before claiming isolation.
