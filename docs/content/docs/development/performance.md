+++
title = "Benchmark and profile"
description = "Compare two local runs and inspect a separate profile."
weight = 20
+++

On Linux, build the private `flow-bench` tool with
`FLOW_BUILD_BENCHMARKS=ON` following the
[CLI guide](https://github.com/moeryomenko/flow/blob/main/benchmarks/support/cli/README.md).

1. Run a case that covers the change on the starting revision. Save output in a fresh directory.
2. Capture a separate CPU profile with Samply or a scheduler trace with Perfetto.
3. Repeat with the same workload, seed and settings after your change.
4. Compare the unprofiled runs with `flow-bench compare`. Check the profiles for an explanation.

{% <devlab.callout type="tip" title="Keep timing and tracing separate"> %}
Profilers add work. Use them to locate a bottleneck and compare unprofiled
measurements to estimate its cost. Report skipped measurements and why.
{% </devlab.callout> %}

The [research archive](https://github.com/moeryomenko/flow/tree/main/docs/performance)
and [lab inventory](https://github.com/moeryomenko/flow/blob/main/docs/platforms/lab-inventory.md)
record past experiments and host details. Use the current workflow for new measurements.

[Local workflow](https://github.com/moeryomenko/flow/blob/main/benchmarks/README.md) · [Capture commands](https://github.com/moeryomenko/flow/blob/main/docs/performance/profiling.md) · [Measurement model](https://github.com/moeryomenko/flow/blob/main/docs/performance/architecture.md)
