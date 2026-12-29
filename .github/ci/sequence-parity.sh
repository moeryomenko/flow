#!/usr/bin/env bash
# Same qualified hosts as execution-contracts.sh. No checkout of external libraries.
set -euo pipefail
: "${FLOW_UT_INCLUDE:?Set FLOW_UT_INCLUDE to the verified Boost.UT include root}"
test -f "$FLOW_UT_INCLUDE/boost/ut.hpp"
case "$FAMILY" in
  gcc) compiler=${FLOW_GCC_CXX:-g++} ;;
  clang) compiler=${FLOW_CLANG_CXX:-clang++} ;;
  *) exit 2 ;;
esac
case "$STANDARD" in 23|26) ;; *) exit 2 ;; esac
case "$SANITIZER" in
  none) flags="-O0" ;;
  address|undefined|thread)
    flags="-O0 -g1 -fno-omit-frame-pointer -fsanitize=$SANITIZER -fno-sanitize-recover=all"
    export UBSAN_OPTIONS=halt_on_error=1 TSAN_OPTIONS=halt_on_error=1
    export ASAN_OPTIONS=halt_on_error=1:detect_leaks=1 ;;
  *) exit 2 ;;
esac
reports="${FLOW_REPORT_DIR:-$PWD/reports}"
mkdir -p "$reports"
root=$(mktemp -d "${RUNNER_TEMP:-/tmp}/flow-seq.XXXXXXXX")
trap 'rm -rf -- "$root"' EXIT
compiler=$(command -v "$compiler")
export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-2}
git rev-parse HEAD
"$compiler" --version | tee "$reports/compiler.txt"
cmake --version
sha256sum "$FLOW_UT_INCLUDE/boost/ut.hpp"
common=(-G Ninja -DCMAKE_CXX_COMPILER="$compiler" -DCMAKE_CXX_STANDARD="$STANDARD"
  -DCMAKE_CXX_EXTENSIONS=OFF -DCMAKE_CXX_STANDARD_REQUIRED=ON
  -DFLOW_EXECUTION_PROFILE=portable -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
  -DCMAKE_CXX_FLAGS="$flags" -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS_DEBUG="")
cmake -S . -B "$root/producer" "${common[@]}" -DFLOW_ENABLE_EXECUTION=ON \
  -DBUILD_TESTING=OFF -DFLOW_BUILD_URING=ON -DFLOW_LIBURING_VERSION=2.15 -DCMAKE_INSTALL_PREFIX="$root/prefix"
cmake --build "$root/producer"
cp "$root/producer/compile_commands.json" "$reports/producer-commands.json"
cmake --install "$root/producer"
mv "$root/prefix" "$root/relocated"
find "$root/relocated" -name features.json -exec cp {} "$reports" \;
test -s "$reports/features.json"
cmake -S tests/execution-v2/contracts -B "$root/consumer" "${common[@]}" \
  -DCMAKE_PREFIX_PATH="$root/relocated" -DFLOW_UT_INCLUDE="$FLOW_UT_INCLUDE"
cp "$root/consumer/compile_commands.json" "$reports"
cmake --build "$root/consumer"
ctest --test-dir "$root/consumer" --show-only=json-v1 > "$reports/tests.json"
status=0
ctest --test-dir "$root/consumer" --no-tests=error --output-on-failure \
  --output-junit "$reports/result.xml" || status=$?
echo "$status" > "$reports/ctest.status"
python3 .github/ci/sequence-parity.py "$reports" "$root"
exit "$status"
