#!/usr/bin/env bash
# Same qualified hosts as execution-contracts.sh. No checkout of external libraries.
set -euo pipefail

# Validate the Boost.UT headers and select the matrix configuration.
: "${FLOW_UT_INCLUDE:?Set FLOW_UT_INCLUDE to the verified Boost.UT include root}"
test -f "$FLOW_UT_INCLUDE/boost/ut.hpp"

case "$FAMILY" in
  gcc) compiler=${FLOW_GCC_CXX:-g++} ;;
  clang) compiler=${FLOW_CLANG_CXX:-clang++} ;;
  *) exit 2 ;;
esac

case "$STANDARD" in
  23 | 26) ;;
  *) exit 2 ;;
esac

case "$SANITIZER" in
  none) flags="-O0" ;;
  address | undefined | thread)
    flags="-O0 -g1 -fno-omit-frame-pointer -fsanitize=$SANITIZER -fno-sanitize-recover=all"
    export UBSAN_OPTIONS=halt_on_error=1 TSAN_OPTIONS=halt_on_error=1
    export ASAN_OPTIONS=halt_on_error=1:detect_leaks=1
    ;;
  *) exit 2 ;;
esac

# Keep reports outside the temporary build tree.
reports="${FLOW_REPORT_DIR:-$PWD/reports}"
mkdir -p "$reports"

root=$(mktemp -d "${RUNNER_TEMP:-/tmp}/flow-routing.XXXXXXXX")
finish() {
  # Preserve diagnostics even if consumer configuration fails.
  local status=$?
  if [[ -d "$root/consumer/completion-reports" ]]; then
    cp -R "$root/consumer/completion-reports" "$reports/"
  fi
  printf '%s\n' "$status" > "$reports/job.status"
  if (( status )); then
    echo FAIL
  elif grep -q '<skipped' "$reports/result.xml"; then
    echo "PASS portable, SKIP hardware"
  else
    echo PASS
  fi > "$reports/summary.txt"
  rm -rf -- "$root"
}
trap 'finish' EXIT
echo 'NOT RUN' > "$reports/ctest.status"
export FLOW_VES_POLICY=${FLOW_VES_POLICY:-auto}

# Record the revision, toolchain and Boost.UT checksum.
compiler=$(command -v "$compiler")
export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-2}

# Clang's static TSan C++ runtime has strong global new/delete definitions.
# Keep the instrumented allocation test's replacements in the executable.
if [[ $FAMILY == clang && $SANITIZER == thread ]]; then
  flags+=" -shared-libsan"
  runtime=$("$compiler" --print-runtime-dir)
  export LD_LIBRARY_PATH="$runtime${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
export FLOW_ROUTE_COMPILER="$compiler"
git rev-parse HEAD | tee "$reports/sha.txt"
"$compiler" --version | tee "$reports/compiler.txt"
cmake --version | tee "$reports/cmake.txt"
sha256sum "$FLOW_UT_INCLUDE/boost/ut.hpp" | tee "$reports/ut.sha256"
grep -q '^5be9e228ba9055917e5c98a042858ae624ca9285e985b8297bd3ac2e2e49967d ' "$reports/ut.sha256"
python3 .github/ci/test-execution-routing.py

# Use the same build settings for Flow and the standalone consumer.
common=(
  -G Ninja
  -DCMAKE_CXX_COMPILER="$compiler"
  -DCMAKE_CXX_STANDARD="$STANDARD"
  -DCMAKE_CXX_EXTENSIONS=OFF
  -DCMAKE_CXX_STANDARD_REQUIRED=ON
  -DFLOW_EXECUTION_PROFILE=portable
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
  -DCMAKE_CXX_FLAGS="$flags"
  -DCMAKE_BUILD_TYPE=Debug
  -DCMAKE_CXX_FLAGS_DEBUG=""
)

# Build Flow and relocate the installation before configuring the consumer.
cmake -S . -B "$root/producer" \
  "${common[@]}" \
  -DFLOW_ENABLE_EXECUTION=ON \
  -DBUILD_TESTING=OFF \
  -DFLOW_BUILD_URING=ON \
  -DFLOW_LIBURING_VERSION="${FLOW_LIBURING_VERSION:-2.15}" \
  -DCMAKE_INSTALL_PREFIX="$root/prefix"

cp "$root/producer/compile_commands.json" "$reports/producer-commands.json"

cmake --build "$root/producer" --verbose 2>&1 | tee "$reports/producer-build.log"
cmake --install "$root/producer"
mv "$root/prefix" "$root/relocated"

find "$root/relocated" -name features.json -exec cp {} "$reports" \;
test -s "$reports/features.json"

# Build the routing contracts against the relocated package.
cmake -S tests/execution-v2/routing -B "$root/consumer" \
  "${common[@]}" \
  -DCMAKE_PREFIX_PATH="$root/relocated" \
  -DFLOW_VES_POLICY="${FLOW_VES_POLICY:-auto}" \
  -DFLOW_UT_INCLUDE="$FLOW_UT_INCLUDE"

cp "$root/consumer/compile_commands.json" "$reports"
cp "$root/consumer/imports.txt" "$reports"
cmake --build "$root/consumer" --verbose 2>&1 | tee "$reports/consumer-build.log"
ninja -C "$root/consumer" -t deps > "$reports/dependencies.txt"

# Check actual initialization in an instrumented executable before any hardware skip.
if [[ $SANITIZER != none ]]; then
  case "$SANITIZER" in
    address) symbol=__asan_init ;;
    undefined) symbol=__ubsan_handle ;;
    thread) symbol=__tsan_init ;;
  esac
  readelf --wide --symbols "$root/consumer/erased-failure" > "$reports/allocator-symbols.txt"
  grep -q "$symbol" "$reports/allocator-symbols.txt"
  rc=0
  "$root/consumer/erased-failure" > "$reports/allocator.log" 2> "$reports/allocator.stderr" || rc=$?
  echo "$rc" > "$reports/allocator.status"
  if (( rc )); then
    cat "$reports/allocator.stderr" >&2
    exit "$rc"
  fi
fi

# Validate the reports even when CTest fails.
ctest --test-dir "$root/consumer" --show-only=json-v1 > "$reports/tests.json"

status=0
ctest --test-dir "$root/consumer" \
  --no-tests=error \
  --output-on-failure --verbose \
  --output-junit "$reports/result.xml" 2> "$reports/ctest.stderr" | tee "$reports/ctest.log" || status=$?
if [[ -f "$root/consumer/Testing/Temporary/LastTest.log" ]]; then
  cp "$root/consumer/Testing/Temporary/LastTest.log" "$reports/"
fi

echo "$status" > "$reports/ctest.status"
python3 .github/ci/execution-routing.py "$reports" "$root"
exit "$status"
