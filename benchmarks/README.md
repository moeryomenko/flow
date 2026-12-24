# Benchmarks

`flow-bench` is a private Linux development tool. It is not part of the
installed Flow package. See the [native CLI guide](support/cli/README.md) for
build prerequisites, commands, workload names and comparison semantics.

```sh
bench=build/bench/benchmarks/support/cli/flow-bench
"$bench" list
"$bench" run --suite core --out artifacts/current
"$bench" report --input artifacts/current --out artifacts/report
```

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

The I/O fixtures require an installed `linux_uring` component. These are
development fixtures, not release gates.
Historical experiment documents describe their original measurements and
are not current operating procedures.

Results depend on hardware, operating conditions, workload and build. Retain
raw observations and environment details when comparing runs; do not infer a
performance guarantee from a single measurement.
