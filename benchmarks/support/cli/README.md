# Native benchmark CLI

`flow-bench` is a private Linux tool. The default Flow build and installed
package don't include it. Build the tool with CMake 4.4 or newer and a C++23
compiler. A prepared offline build can use the unpacked dependency archives.

```sh
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DSCHED_FLOW_BUILD_BENCHMARKS=ON \
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
  -DFETCHCONTENT_SOURCE_DIR_GOOGLEBENCHMARK=/path/to/benchmark-1.9.4 \
  -DFETCHCONTENT_SOURCE_DIR_NANOBENCH=/path/to/nanobench-4.3.11
cmake --build build/bench --target flow-bench
bench=build/bench/benchmarks/support/cli/flow-bench
```

The build requires the nlohmann-json 3.12 CMake package. The engine target
uses nanobench 4.3.11 (MIT) and Google Benchmark 1.9.4 (Apache-2.0) from their
installed packages or the pinned archives in its CMake configuration.
The reporter and CLI checks use boost-ext/ut from the include directory
selected at configure time. Benchmark dependencies stay out of Flow's install
and exports.

```sh
"$bench" list
"$bench" run --suite core --out artifacts/base
"$bench" baseline save --input artifacts/base --out baselines/local.json
"$bench" run --suite core --out artifacts/current
"$bench" compare --baseline baselines/local.json --input artifacts/current --out artifacts/diff
"$bench" report --input artifacts/current --out artifacts/report
```

Each selected case uses ten independent processes by default. `--processes`
changes that count. Each child records its own samples. The parent records one
median per process and retains the individual child runs under the output
directory. The queue round trip uses nanobench epochs. Scheduler submit/wait
uses one Google Benchmark driver and a separate Flow hosted worker.
`compare` works offline and defaults to a 5% threshold with a deterministic
95% independent bootstrap interval. Use `--threshold`, `--seed` or `--method`
to select the development comparison rule. An input source with actual AB/BA
block metadata is required for `--method paired`.

```sh
"$bench" profile --tool samply --case scheduler/submit_wait \
  --input artifacts/current --out artifacts/cpu
"$bench" profile --tool perfetto --case scheduler/submit_wait \
  --input artifacts/current --out artifacts/sched
"$bench" report --input artifacts/current --profiles artifacts/cpu artifacts/sched \
  --out artifacts/profile-report
```

Supply `--tool-exe` to select a native profiler outside `PATH` and
`--trace-processor` to select Perfetto's native query executable. Perfetto
requires accessible `traced` and `traced_probes` services with scheduling
events. Pass `--ftrace-instance NAME` to select an existing private tracefs
instance. Capture writes its configuration and validation receipt alongside
the trace. `profile --input` binds the recording to the original run ID, workload
case, ELF build ID and seed. Linked reports copy retained artifacts into their
own directory for offline viewing. Only clean timing runs participate in
comparison. Explicit recording without valid evidence fails with exit 2.

`compare` returns 0 for a conclusive check without regression, 1 for a
regression, or 2 for invalid or blocked evidence. Preserve the raw input and
use a fresh directory for each run, comparison, report or profile.
## Workloads

The default `smoke` suite runs the queue and scheduler cases. Use
`--suite core` for all eight cases or `--case NAME` for a single case.

| Case | Engine | One operation |
| --- | --- | --- |
| `queue/roundtrip` | nanobench | Push and pop one value in a capacity-two queue |
| `scheduler/submit_wait` | Google Benchmark | Submit to a run loop and wait for completion |
| `memory/slab_roundtrip` | nanobench | Allocate and release 128 bytes with 64-byte alignment |
| `cpu/task_submit` | Google Benchmark | Submit and complete one task on a fixed pool |
| `ves/affine_f32` | Google Benchmark | Dispatch a registered affine kernel over 1024 floats |
| `parallel/task_submit` | Google Benchmark | Complete one task per iteration with two concurrent drivers and two workers |
| `io/file_roundtrip` | nanobench | Write and read 4096 bytes in a memory-backed file |
| `tcp/loopback_send` | nanobench | Send and receive 4096 bytes over a loopback connection |

The vector case requires a certified pinned vector worker. File and TCP use
the optional Linux provider. For the tested provider build, add
`-DSCHED_FLOW_BUILD_URING=ON -DSCHED_FLOW_LIBURING_VERSION=2.15` to the
configure command. A missing provider or unsupported vector capability
produces an unavailable row with a reason in the core suite. Explicitly
requesting an unavailable case exits with code 2. A failed operation or
incorrect result stops the run. Only raw child records contain engine
repetitions and epoch populations. The parent records process medians.
