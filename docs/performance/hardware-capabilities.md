# Benchmark hardware capabilities

Benchmark results depend on the execution environment. Record affinity,
CPU and memory limits, processor features, frequency policy and available
performance counters alongside results. Visible cgroup limits can overestimate
available capacity when a namespace hides higher ancestors. Advertised PMU
features do not establish that events are accessible to the process.

For current workload and profiling commands, see the
[benchmark guide](../../benchmarks/README.md) and [profiling](profiling.md).
The [Linux cgroup v2 documentation](https://docs.kernel.org/admin-guide/cgroup-v2.html)
describes resource limits and delegation.
