# Benchmark profiling

The private Linux `flow-bench` tool can link a Samply CPU profile or a
Perfetto scheduling trace to a benchmark run. Build it as described in the
[native CLI guide](../../benchmarks/support/cli/README.md), then use fresh
output directories for each capture:

```sh
bench=build/bench/benchmarks/support/cli/flow-bench
"$bench" run --case scheduler/submit_wait --out artifacts/current
"$bench" profile --tool samply --case scheduler/submit_wait \
  --input artifacts/current --out artifacts/cpu
"$bench" profile --tool perfetto --case scheduler/submit_wait \
  --input artifacts/current --out artifacts/sched
"$bench" report --input artifacts/current --profiles artifacts/cpu artifacts/sched \
  --out artifacts/profile-report
```

The input binds each capture to its run ID, workload case, ELF build ID and
seed. Perfetto requires accessible `traced` and `traced_probes` services with
scheduling events; `--ftrace-instance NAME` selects an existing private
tracefs instance. Use `--tool-exe` or `--trace-processor` for executables
outside `PATH`. Explicit recording without valid evidence exits with code 2.
The report copies retained profiles for offline viewing. Only clean timing
runs participate in comparison.

Profiles are diagnostic observations, not timing comparisons. Record the
profiler, workload and environment when interpreting them, and do not
normalize whole-command counters by a measurement-phase operation count.
