# Flow benchmark reporter

The standalone reporter includes TSV examples and expected outputs.
`flow-reporter` is a private C++23 target; it is not installed with Flow. The
JSON run input is version 1. Its measurement observations identify process
repetitions, epochs, engine repetitions, or aggregates; only process
repetitions support a comparison between runs. Paired mode requires unique,
matching block IDs. Revision and working-tree state can differ. The workload and environment
must be comparable. Use unprofiled timings for the comparison.

Each JSON process observation has a unique process ID, and IDs must not
overlap the two runs. Give paired observations matching block IDs and
balanced `AB` or `BA` orders. The JSON representation records the metric,
unit, direction, case geometry, samples, observation type, counter scope,
loss and its reason, plus raw latency populations or histogram bins when
those justify a percentile. Histogram percentiles use upper-bin bounds;
exact maxima require individual observations. Record open-loop arrival,
rejection, expiration, drop, never-submitted and deadline counts as distinct
metrics. Unavailable data carries a reason instead of a fabricated value.
See `examples/run.json` for a deliberately incomplete synthetic environment;
its missing metadata prevents a run-level comparison.

The target requires an installed nlohmann/json CMake config package, version
3.11 or newer; 3.12.0 was used for local GCC and Clang checks. Upstream is
https://github.com/nlohmann/json and its license is MIT. Tests use boost-ext/ut
at commit f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c (Boost Software License
1.0); provide its include directory with `FLOW_UT_INCLUDE` to build offline.
If explicitly enabled with `FLOW_REPORTER_FETCH_JSON`, the fallback uses the
upstream 3.12.0 release archive at
https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz,
SHA-256 `42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa`.

Build and verify the standalone reporter with CMake 4.4 or newer.

```sh
cmake -S benchmarks/support/reporter -B build/reporter -DFLOW_UT_INCLUDE=/path/to/include
cmake --build build/reporter
ctest --test-dir build/reporter --output-on-failure
```

The standalone `flow-report` test driver reads two TSV files and writes a
terminal, Markdown, HTML or JSON report to standard output. A valid
comparison returns 0 regardless of direction. Invalid or incompatible
inputs return 2. Baseline publication uses a same-filesystem hard link and fails
if the destination exists or the filesystem does not support hard links.
