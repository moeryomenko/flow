#!/usr/bin/env bash
# Run from the Flow checkout. Each invocation gets a fresh output directory.
set -euo pipefail
compiler=${1:?gcc or clang}
profile=${2:?release, asan, lsan, ubsan or tsan}
out=${3:?new absolute path}
[[ $out == /* && ! -e $out ]] || { echo "Use a fresh absolute output path" >&2; exit 2; }
case "$compiler" in
  gcc) cxx=${CXX:-g++}; family=GNU ;;
  clang) cxx=${CXX:-clang++}; family=Clang ;;
  *) exit 2 ;;
esac
case "$profile" in
  release) san= ;;
  asan) san=address; export ASAN_OPTIONS=halt_on_error=1:detect_leaks=1 ;;
  lsan) san=leak ;;
  ubsan) san=undefined; export UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ;;
  tsan) san=thread; export TSAN_OPTIONS=halt_on_error=1:exitcode=66 ;;
  *) exit 2 ;;
esac
if [[ $san == leak || $san == address ]]; then
  export LSAN_OPTIONS=exitcode=23:detect_leaks=1
fi
flags=
if [[ -n $san ]]; then
  flags="-fsanitize=$san -fno-sanitize-recover=all -fno-omit-frame-pointer -g1"
fi
rounds=${FLOW_QUEUE_ROUNDS:-11}
unset CXXFLAGS LDFLAGS
export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-2}
reports="$out/reports"
mkdir -p "$reports"
exec > >(tee "$reports/run.log") 2>&1
root=$PWD
ci=$root/.github/ci
build=$out/build
ut=$out/ut
test_env=(-DCMAKE_CXX_COMPILER="$cxx" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DFLOW_QUEUE_SANITIZER="$san")
if [[ -n $san ]]; then
  test_env+=(-DCMAKE_BUILD_TYPE=Debug)
fi
{
  printf 'revision=%s\ncompiler=%s\nprofile=%s\nflags=%s\nrounds=%s\nseed=137\n' \
    "${GITHUB_SHA:-local}" "$compiler" "$profile" "$flags" "$rounds"
  printf 'ASAN_OPTIONS=%s\nLSAN_OPTIONS=%s\nTSAN_OPTIONS=%s\nUBSAN_OPTIONS=%s\n' \
    "${ASAN_OPTIONS:-}" "${LSAN_OPTIONS:-}" "${TSAN_OPTIONS:-}" "${UBSAN_OPTIONS:-}"
  "$cxx" --version
  cmake --version
  ninja --version
  python3 --version
  uname -srmo
  grep -m1 'model name' /proc/cpuinfo || true
  grep Cpus_allowed_list /proc/self/status || true
  sha256sum include/flow/ext/queue.hpp
} | tee "$reports/environment.txt"
if [[ $san == leak || $san == address ]]; then
  "$cxx" -std=c++23 -O0 -g "-fsanitize=$san" "$ci/queue-leak.cpp" -o "$out/leak-control"
  python3 "$ci/queue-leak.py" "$out/leak-control" "$reports"
fi
cmake -S tools/native-format/ci-ut -B "$out/check-ut" -G Ninja \
  -DFLOW_UT_HINT="${FLOW_UT_INCLUDE:?directory containing boost/ut.hpp}" -DFLOW_UT_OUTPUT="$ut"
extra=()
if [[ -n ${QUEUE_JSON_SOURCE:-} && -n ${QUEUE_PUGI_SOURCE:-} ]]; then
  extra+=(-DFLOW_REPORTER_FETCH_JSON=ON -DFLOW_TEST_FETCH_PUGIXML=ON
    -DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON="$QUEUE_JSON_SOURCE"
    -DFETCHCONTENT_SOURCE_DIR_PUGIXML="$QUEUE_PUGI_SOURCE")
fi
bench=OFF
targets=(flow-queue-tests flow-queue flow-static-queue flow-static-queue-noalloc)
if [[ $profile == release ]]; then
  bench=ON
  extra+=(-DFLOW_QUEUE_ROUNDS="$rounds")
  targets+=(flow-queue-benchmarks)
fi
cmake --preset "$compiler" -B "$build" "${test_env[@]}" "${extra[@]}" \
  -DFLOW_UT_INCLUDE="$ut" -DFLOW_BUILD_QUEUE_TESTS=ON \
  -DFLOW_BUILD_QUEUE_BENCHMARKS="$bench"
grep -Fq "set(CMAKE_CXX_COMPILER_ID \"$family\")" "$build"/CMakeFiles/*/CMakeCXXCompiler.cmake
cmake --build "$build" --target "${targets[@]}"
run_suite() {
  local dir=$1 suite=$2 filter=$3
  ctest --test-dir "$dir" -R "$filter" --output-on-failure --no-tests=error \
    --output-junit "$reports/$suite.xml"
  python3 "$ci/queue-report.py" suite "$reports/$suite.xml" "$suite"
}
run_suite "$build" source '^(flow-queue|flow-static-queue(-noalloc)?|flow\.queue\.(public|deterministic|model))$'
if [[ $bench == ON ]]; then
  run_suite "$build" smoke '^flow\.queue\.(count-parent|count-commit|benchmark-smoke)$'
fi

# Use a clean package, then compile a new instrumented consumer of the moved install.
cmake --preset "$compiler" -B "$out/producer" -DBUILD_TESTING=OFF \
  -DCMAKE_CXX_COMPILER="$cxx" -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_INSTALL_PREFIX="$out/prefix"
cmake --build "$out/producer" --target install
mv "$out/prefix" "$out/moved"
pkg=$out/moved/lib/cmake/flow
test -f "$pkg/flow-config.cmake"
python3 "$ci/queue-report.py" package "$out" "$root"
mkdir -p "$out/fixtures/consumer"
cp -r tests/queue-protocol "$out/fixtures/queue-protocol"
cp tests/consumer/{static-queue.cpp,static-queue-noalloc.cpp,erased-allocation.cpp,queue.cmake} "$out/fixtures/consumer/"
cmake -S "$out/fixtures/queue-protocol" -B "$out/consumer" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release "${test_env[@]}" -DFLOW_UT_INCLUDE="$ut" \
  -Dflow_DIR="$pkg" -DCMAKE_PREFIX_PATH="$out/moved" -DBUILD_TESTING=ON
cmake --build "$out/consumer"
python3 "$ci/queue-report.py" flags "$out" "$san" "$root"
run_suite "$out/consumer" installed '^(flow\.queue\.public|flow-static-queue(-noalloc)?)$'
test ! -e "$out/prefix"
python3 "$ci/queue-report.py" package "$out" "$root"
sha256sum "$pkg/flow-config.cmake" "$out/moved/include/flow/ext/queue.hpp" > "$reports/installed.sha256"
if [[ $san == thread ]]; then
  for tree in build consumer; do
    ctest --test-dir "$out/$tree" --repeat until-fail:10 -R '^flow-static-queue$' \
      --no-tests=error --output-on-failure | tee "$reports/repeat-$tree.log"
  done
fi
if [[ $bench == ON ]]; then
  cmake --build "$build" --target flow-queue-compare
  python3 "$ci/queue-report.py" benchmark \
    "$build/benchmarks/queue-protocol/results/Release" "$rounds" "$out/benchmark"
  cp "$reports/environment.txt" "$out/benchmark/"
fi
