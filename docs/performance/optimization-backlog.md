# Performance investigation backlog

> Historical record: the experiments and tooling described below are no
> longer current procedures. See the [benchmark guide](../../benchmarks/README.md) for current use.

## PERF-OBS-01 · Attribute native CPU producer lag

This investigation has priority because producer-lag failures reduce the
usable evidence for subsequent CPU comparisons. See [the archived local results](archive/research-results.md).

## PERF-OBS-02 · Attribute registered VES affine cost

| Field | Observation or proposed investigation |
|---|---|
| Affected component | Registered AVX2 VES affine dispatch |
| Affected source locations | `benchmarks/cpu-workloads/lifecycle.cpp`, `src/cpu/kernels/avx2.cpp`, `src/cpu/kernels/affine.hpp` |
| Observed bottleneck | VES delivered 0.197 times TS throughput and consumed 5.076 times the CPU per verified completion at 1,310,720 elements |
| Supporting measurements | Twelve held-out pairs, on one frozen logical CPU, throughput interval [0.194, 0.202] and CPU cost interval [4.949, 5.188]. The separate VES recording at the same frozen geometry had 387 samples with prominent unresolved libc addresses and the registered AVX2 kernel. The TS recording had 107 samples and primarily attributed them to the completion function containing the scalar source loop. |
| Root-cause hypothesis | Kernel code generation, segmentation, and dispatch coordination can contribute different shares of the excess cost. Whole-process sampling also includes buffer preparation and result verification. |
| Proposed modification | Attribute the libc addresses with symbols and capture worker phase durations. Compare same-kernel contiguous and segmented execution while holding geometry and placement fixed. |
| Expected effect | Quantify where the VES path spends additional CPU per operation |
| Correctness invariants | Preserve affine outputs, SIMD tail correctness, lease lifetime, and one receiver completion per accepted dispatch |
| Potential regressions | Changed geometry may affect cache behavior, fairness and completion latency |
| Required experiments | Matched TS and VES kernel baseline, segment-size sweep, counter-disabled paired comparison, and independent diagnostic recordings |
| Acceptance criteria | Explain the CPU-cost difference with aligned measurements before evaluating any runtime change. Retain the frozen throughput and CPU-cost gates. |
| Fallback strategy | Retain existing fixed policies and registered kernel behavior |
| Implementation status | Attribution pending |
| Evidence status | Comparison `FAIL`, attribution `INCONCLUSIVE` |

## PERF-OBS-03 · Attribute TS and VES sibling interference

| Field | Observation or proposed investigation |
|---|---|
| Affected component | SMT-aware worker placement and core permits |
| Affected source locations | `benchmarks/cpu-workloads/saturated_smt.cpp`, `src/cpu/workers/fabric.cpp` |
| Observed bottleneck | Shared-core completion throughput was 0.574 times matched isolation. VES completed 0.492 times as much work and its p99 rose to 1.068 times isolation. |
| Supporting measurements | Ten fixed-two-permit paired blocks with continuous backlog. Aggregate sibling interval [0.557, 0.578], VES p99 interval [1.053, 1.095]. Separate-core aggregate interval [0.975, 1.005]. |
| Root-cause hypothesis | Shared execution resources and cache hierarchy contention may contribute to the sibling effect alongside worker dispatch coordination. |
| Proposed modification | Attribute the bottleneck with matched worker-scope counters and compare existing fixed and adaptive placement policies at controlled offered load. |
| Expected effect | Estimate which workload pairs benefit from physical-core-first placement and quantify the CPU capacity cost of that choice. |
| Correctness invariants | Preserve operation identity, core permits, completion accounting, and the per-class retirement and latency guards. |
| Potential regressions | Additional cores can increase power and shared-cache pressure. Another class may see reduced capacity or higher tail latency. |
| Required experiments | Same pinned geometry with counter diagnostics, held-out policy blocks, and matched open-loop load and deadlines. |
| Acceptance criteria | Explain the measured interference and demonstrate a policy improvement that meets per-class guardrails across the frozen family. |
| Fallback strategy | Retain existing fixed policies. |
| Implementation status | Attribution pending |
| Evidence status | Sibling placement `FAIL`, separate-core aggregate `INCONCLUSIVE` |

## PERF-OBS-04 · Explain shared allocator scaling

| Field | Observation or proposed investigation |
|---|---|
| Affected component | Shared scheduler resource |
| Affected source locations | `src/memory/resource.cpp`, `src/memory/worker_heap.hpp` |
| Observed bottleneck | Shared-resource allocation churn had substantially lower four-worker throughput than the matched jemalloc and TCMalloc adapters |
| Supporting measurements | Eight pairs per external reference, with median reference/baseline ratios of 9.219× and 23.344× and matching allocation witnesses |
| Root-cause hypothesis | Time acquiring the shared resource mutex and contention inside the shared heap contribute to the difference |
| Proposed modification | Attribute lock and allocation time with a worker-count sweep. Evaluate per-worker resources as a matched intervention if the attribution supports it |
| Expected effect | Reduce shared-resource serialization where worker ownership is valid |
| Correctness invariants | Preserve allocation origin, alignment, fallback semantics, cross-thread frees, and resource lifetime |
| Potential regressions | Higher retained memory, remote return backlog, and handoff costs |
| Required experiments | Single- and multi-worker local reference comparisons, remote returns, pressure and integrated service |
| Acceptance criteria | Explain the observed scaling difference and satisfy existing throughput, fairness, and retention gates on held-out workloads |
| Fallback strategy | Retain the shared resource and existing binding policy |
| Implementation status | Attribution pending |
| Evidence status | Matched fixture throughput difference observed. Lock attribution pending |

## PERF-OBS-05 · Attribute the remote-return drain cost

| Field | Observation or proposed investigation |
|---|---|
| Affected component | Worker allocator remote return and owner drain |
| Affected source locations | `src/memory/worker.cpp`, `src/memory/worker_heap.hpp` |
| Observed bottleneck | Corrected sibling ring fixture throughput was 0.626× owner-local throughput. The separate-core contrast remained inconclusive |
| Supporting measurements | Eight pairs per placement, observed sibling interval 0.518–0.878, with exact producer and drain counts |
| Root-cause hypothesis | The freeing thread's queue publication and the owner's rotating slab scan contribute distinct costs |
| Proposed modification | Attribute both costs by backlog pattern and slab occupancy. Compare a bounded drain schedule only after locating the dominant phase |
| Expected effect | Lower confirmed per-return cost without increasing oldest queue age |
| Correctness invariants | Preserve producer/owner synchronization, payload lifetime, bounded retention, and successor retirement accounting |
| Potential regressions | Larger retained queues, delayed reuse, and per-owner starvation |
| Required experiments | Continuous and bursty fan-in/fan-out, sibling and cross-core placement, worker retirement, and mixed-service load |
| Acceptance criteria | Matched useful work, bounded backlog and age, and independent improvement without per-class regression |
| Fallback strategy | Keep existing queue publication and owner collection behavior |
| Implementation status | Attribution pending |
| Evidence status | Sibling contrast `FAIL`; separate-core contrast `INCONCLUSIVE` |

## PERF-OBS-06 · Verify LTO impact on integrated work
