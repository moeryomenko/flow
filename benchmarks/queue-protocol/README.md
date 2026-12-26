# Bounded queue protocol comparison

These optional C++23 targets link flow::extensions. Nothing is installed.
For the root test build, use the normal Flow test dependencies and set
FLOW_UT_INCLUDE to the directory containing boost/ut.hpp. Python 3.10+
is required for generation and analysis. Both options default to OFF.

```sh
cmake -S . -B build/protocol -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=ON -DFLOW_UT_INCLUDE="$UT" \
  -DFLOW_BUILD_QUEUE_TESTS=ON -DFLOW_BUILD_QUEUE_BENCHMARKS=ON
cmake --build build/protocol --target flow-queue-tests flow-queue-benchmarks
ctest --test-dir build/protocol -L '^queue-(protocol|benchmark)$' \
  --no-tests=error --output-on-failure
cmake --build build/protocol --target flow-queue-compare
```

With a multi-config generator select --config Release and ctest -C Release.
For benchmarks alone set BUILD_TESTING=OFF, omit FLOW_BUILD_QUEUE_TESTS
and build flow-queue-compare. The separate FLOW_BUILD_BENCHMARKS CLI
does not need to be enabled. CTest only checks execution, IDs and
notification counts. Elapsed time is never an acceptance threshold.

The full target writes raw.csv and summary.csv under
benchmarks/queue-protocol/results/<config>/run-* in the build tree. Keep
the printed directory with your compiler, host, CPU placement and revision
metadata. Set FLOW_QUEUE_ROUNDS for at least two paired rounds (default 11).
One warm-up is excluded. Order is shuffled with seed 137. Each transfer
covers a push and pop. For threaded cases wall time includes the start
signal, recording IDs, closure and drain. Worker creation, joins and
validation are outside the measured interval. CPU time is process-wide.
The delta is the median of paired wall-time changes in percent. A positive
delta indicates slower transfers. Quartiles describe spread.

The four uninstrumented executables compare the algorithms from ae75f602,
only wrap, only predicate arming, and 1d894b99 with both changes. All use
the current mutex and sequentially consistent readiness publication.
For digest verification only, variants.py restores the original release
store and checks both historical headers against their pinned hashes. If the
header changes, review the baseline and transformation. No Git history
or downloads are needed. Separate count executables verify calls to
readiness_.notify_all, excluding the mutex notifications.

The deterministic test pauses outside the lock and uses real atomic waits.
These hooks cannot establish kernel parking. The model separately tracks
blocked readers and writers. The public target has no hooks.
To test the relocated package, configure tests/queue-protocol as a standalone
CMake project with CMAKE_PREFIX_PATH and FLOW_UT_INCLUDE. Keep the sibling
tests/consumer sources in place. Build and run CTest in that build directory.

## Static storage and race detection

Both static targets compile the same static-queue.cpp checks with exceptions
disabled. For a separate Debug build enable FLOW_BUILD_QUEUE_TESTS and set
FLOW_QUEUE_SANITIZER=thread. Use target options only. Global sanitizer flags
would also instrument the independent allocator test.

- flow-static-queue links static-threaded.cpp and exercises handoff, refill,
  FIFO drain, cancellation and close with real threads. The barrier starts
  competing calls together. Either legal winner may complete the operation.
- flow-static-queue-noalloc links the original replacement operators from
  erased-allocation.cpp. It forbids calls to the ordinary scalar operator new
  during the shared checks. It does not intercept every allocation API.

Run both with ctest -R '^flow-static-queue(-noalloc)?$' --no-tests=error.
The Linux CI driver also checks both object files for TSan callbacks,
executes the functional test ten more times per tree under TSan, and requires
the guard process to terminate with SIGABRT for a deliberate --probe-new call.
The normal build with queue tests disabled keeps the original allocation
check under its historical name.

## Local container checks

Use Linux x86-64 with local rootless Podman. From the Flow root, choose a
new output directory outside the checkout. The first command builds the
pinned image. The second uses its full local ID without pulling an image.

```sh
out=$(mktemp -d)
python3 .github/ci/queue-matrix.py --engine podman --preflight-only --out "$out/check"
python3 .github/ci/queue-matrix.py --engine podman --image-id "$(cat "$out/check/image.id")" --out "$out/matrix"
```

Read `check/preflight/report.json` and the per-probe logs. Preflight checks
the engine, read-only source, writable output, capabilities, seccomp,
no-new-privileges and pinned packages. GCC and Clang each run the ordinary
queue consumer under TSan and a deliberate 123-byte leak under ASan and
standalone LSan. Zero in the probe table means the validator succeeded.
The leaking process itself must exit 23 with the expected diagnostic.
A runtime error or a blocked tracer fails the probe. Preserve the logs
and use a compatible host with the same protections for a retry.

The separate matrix writes `matrix/summary.json`, per-job JUnit and
relocation receipts, plus Release CSVs. A successful preflight alone
does not qualify the matrix. For uncommitted changes keep the diff with
the reports and set FLOW_PATCH_SHA256 to its SHA-256 digest.

The public suite covers all four producer/consumer combinations from one
to two threads per role at capacities 1, 2, 3, 7 and 64. Only a sole
reader checks per-producer FIFO. Both waiter lists are exercised after
head, middle and tail cancellation, including a subsequent append.
The instrumented suite checks that a throwing pop or try_pop retires
the claimed slot and notifies a registered writer before it resumes.
The model bounds each role to two synchronous and two asynchronous
participants. These checks make no fairness guarantee.
