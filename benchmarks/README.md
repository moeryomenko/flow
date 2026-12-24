# Local development benchmarks

Use `flow-bench` on the same machine before and after each task. The
[CLI guide](support/cli/README.md) covers the optional Linux build and
workloads. The default smoke suite measures the queue and scheduler.
For a component change, use its `--case NAME` and profile that case.
Use `--suite core` when the change spans all eight workloads.

## Before editing

Build the starting revision. Use a fresh directory for this task and
keep the same settings for the second run. This example profiles the
scheduler in the smoke suite.

```sh
bench=build/bench/benchmarks/support/cli/flow-bench
out=.agent/tasks/BEAD_ID
"$bench" run --suite smoke --out "$out/before"
"$bench" profile --tool samply --case scheduler/submit_wait \
  --input "$out/before" --out "$out/before-cpu"
```

Replace `BEAD_ID` with the task ID. Use the available profiler for both
runs. For scheduling traces, see [Perfetto](../docs/performance/profiling.md).
If a workload or profiler is unavailable, record the reason.

## After the change

Run the relevant correctness tests. Reconfigure and rebuild the benchmark
with the same options to refresh the recorded revision.

```sh
cmake -S . -B build/bench
cmake --build build/bench --target flow-bench
"$bench" run --suite smoke --out "$out/after"
"$bench" profile --tool samply --case scheduler/submit_wait \
  --input "$out/after" --out "$out/after-cpu"
"$bench" compare --baseline "$out/before" --input "$out/after" --out "$out/diff"
```

Read the medians, percentage changes and uncertainty in `diff/report.md`.
Compare the two profiles for changes in where the workload spends time.
Report the observations and any limits in the task. The initial run is the
baseline. No external score or fixed performance target is required.

## Standalone fixtures

The `perf-obs-02`, `cpu-workloads`, `memory`, `pressure-workloads`,
`io-workloads`, and `scan` directories retain standalone native fixtures.
Their CMake projects can be configured separately against an installed Flow
package where required. For example, after installing Flow into `prefix`:

```sh
cmake -S benchmarks/cpu-workloads -B build/cpu-workloads -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$PWD/prefix" \
  -DBUILD_TESTING=OFF
cmake --build build/cpu-workloads
```

The I/O fixtures require an installed `linux_uring` component.
