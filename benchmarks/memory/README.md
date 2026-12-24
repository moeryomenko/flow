# Memory workloads

The standalone `flow-memory` executable measures a single thread allocating,
touching and freeing batches of blocks with the system allocator.

```sh
cmake -S benchmarks/memory -B build/memory -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/memory --target flow-memory
build/memory/flow-memory 64 32 10
```

The arguments are bytes per allocation, blocks per batch and rounds.
The JSON result contains the total number of allocations and elapsed time
in nanoseconds. Sizes range from 16 to 131072 bytes, batches from 1 to 4096
blocks and rounds from 1 to 10000. A live batch is limited to 64 MiB.

For the hosted scheduler fixture, install Flow into `prefix` and provide
Boost.UT and the nlohmann/json CMake package. Use a separate build directory.

```sh
cmake -S benchmarks/memory -B build/memory-scheduler -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$PWD/prefix" \
  -DSCHED_FLOW_MEMORY_SCHEDULER_BENCH=ON \
  -DFLOW_UT_INCLUDE=/path/to/boost-ut/include
cmake --build build/memory-scheduler
ctest --test-dir build/memory-scheduler --output-on-failure --no-tests=error
```

See the [benchmark guide](../README.md) for the unified timing and profiling
commands.
