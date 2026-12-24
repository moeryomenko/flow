# Affine workload diagnostics

This standalone project builds against an installed `flow::runtime`.
It exercises the affine kernel, dispatch, placement and measurement paths.
Use the same compiler and build type as the installed product. The tests
require Boost.UT and the nlohmann/json 3.12 CMake package.

```sh
cmake -S benchmarks/perf-obs-02 -B build/affine -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$PWD/prefix" \
  -DFLOW_UT_INCLUDE=/path/to/boost-ut/include
cmake --build build/affine
taskset -c 2 ctest --test-dir build/affine --output-on-failure --no-tests=error
```

Replace CPU 2 with a logical CPU allowed by the process affinity mask.
For the counter tests, build and install Flow with `SCHED_FLOW_PERF_OBS_02=ON`
and configure the fixture with `PERF_OBS_02_RUNTIME_COUNTERS=ON`. CMake
checks that the fixture and the installed runtime agree on this option.

The [archived report](../archive/perf-obs-02-report.md) describes the
original experiment. The [benchmark guide](../README.md) covers current
measurements and profiling.
