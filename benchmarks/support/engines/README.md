# Benchmark engines

This private support library owns registered callables. A fixture captured by
reference must outlive `registry::run()` and all threads it starts. Registry
mutation and execution are serialized by the caller; callbacks registered with
multiple driver threads must be thread safe. Do not throw from a callback.
`step.worker_index()` identifies the Google Benchmark driver thread, not a
Flow scheduler worker. `flow_workers()` records the separate fixture geometry;
for an internal worker pool use one driver thread and set this value explicitly.
Optional `prepare`, `verify`, and `teardown` callbacks bracket measurement once
per registered case. The engine's warmup runs after preparation and before its
measured samples. Verification runs after all driver threads finish; teardown
runs after verification or a measurement/verification failure. If preparation
throws, it must clean up its own partial state. Teardown must not throw during
exception handling. Google Benchmark initialization, registration, and shutdown
are process-global: the adapter requires exclusive ownership and clears existing
Google Benchmark registrations. Do not mix it with another Google Benchmark
driver in the same process.

Each nanobench sample is an epoch, not an independent process repetition.
Its counters, when available, cover the calling thread only. Values are per
logical operation: `batch` is the number of operations in one callback call.
Google samples are repetitions. Their wall time is Google Benchmark accumulated
real time divided by total driver iterations; with multiple drivers this is
mean driver time per iteration, not elapsed time for the whole run. Process CPU
is reported only for one driver, using Google Benchmark process CPU mode.
Aggregate ratio values are dimensionless, and time aggregates are in seconds
per operation. These records are an engine boundary and do not establish
statistical independence or a performance verdict.

Pinned source fallbacks are nanobench 4.3.11 (MIT,
https://github.com/martinus/nanobench) and Google Benchmark 1.9.4 (Apache-2.0,
https://github.com/google/benchmark). CMake accepts FetchContent source
providers or `FETCHCONTENT_SOURCE_DIR_NANOBENCH` and
`FETCHCONTENT_SOURCE_DIR_GOOGLEBENCHMARK` for prepared offline sources.
Set `FLOW_UT_INCLUDE` or `FLOW_BENCH_UT_INCLUDE_DIR` to the boost-ext/ut
include directory for unit tests. Google Benchmark tests and installation
are disabled for the
fallback; neither engine is installed by this directory.
Clang 23 reports an upstream `__COUNTER__` extension under Google Benchmark's
own pedantic error flags; the fallback demotes only that diagnostic on the
upstream target. First-party targets retain their normal diagnostics.
