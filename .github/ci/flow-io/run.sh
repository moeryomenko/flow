#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
: "${OUTPUT_DIR:?}" "${COMPILER:?}" "${PROFILE:?}"
root=$PWD
script="$root/.github/ci/flow-io"
out=$(realpath -m "$OUTPUT_DIR")
mkdir -p "$(dirname "$out")"
mkdir "$out"
ev="$out/evidence"
mkdir "$ev"
exec > >(tee "$ev/job.log") 2>&1
case "$COMPILER" in
  gcc) export CC=gcc CXX=g++ ;;
  clang) export CC=clang CXX=clang++ ;;
  *) exit 2 ;;
esac
flags=(-fno-omit-frame-pointer)
case "$PROFILE" in
  plain) ;;
  asan) flags+=(-fsanitize=address) ;;
  ubsan) flags+=(-fsanitize=undefined -fno-sanitize-recover=undefined) ;;
  tsan) flags+=(-fsanitize=thread)
        if [[ $COMPILER == gcc ]]; then flags+=(-Wno-error=tsan); fi ;;
  *) exit 2 ;;
esac
[[ $(uname -sm) == 'Linux x86_64' ]]
[[ -z ${LD_PRELOAD:-} ]]
unset CXXFLAGS CFLAGS LDFLAGS CMAKE_PROJECT_INCLUDE CMAKE_PROJECT_TOP_LEVEL_INCLUDES
git rev-parse HEAD | tee "$ev/commit.txt"
if [[ -n ${GITHUB_SHA:-} ]]; then [[ $(git rev-parse HEAD) == "$GITHUB_SHA" ]]; fi
uname -a
"$CXX" --version
cmake --version
ctest --version
ninja --version
python3 --version
pkg-config --modversion liburing
pkg-config --exact-version=2.15 liburing
if [[ -r /proc/sys/kernel/io_uring_disabled ]]; then cat /proc/sys/kernel/io_uring_disabled; fi
read -ra libs <<< "$(pkg-config --cflags --libs liburing)"
"$CXX" -std=c++23 -O1 -g "${flags[@]}" "$script/probe.cpp" "${libs[@]}" -o "$out/probe"
timeout 20 "$out/probe" | tee "$ev/probe.log"
grep -q '^kernel-nop-ok liburing=2\.15 ' "$ev/probe.log"
test -f tests/io/adaptive_model.hpp
test -f tests/io/hybrid_model.hpp
grep -q 'register_adaptive_tests();' tests/io/uring_hybrid.cpp
grep -q 'repeated_native_density;' tests/io/uring_retirement.cpp
grep -q 'stale or duplicate cancellation during density change' tests/net/sockets.cpp
grep -q 'sparse_partial_suffix' tests/io/uring_retirement.cpp
grep -q 'sparse_socket_slots' tests/net/sockets.cpp
# Flow verifies the exact SHA256 of Boost.UT in this step.
cmake -S tools/native-format/ci-ut -B "$out/ut" -G Ninja \
  -DFLOW_UT_HINT="${FLOW_UT_INCLUDE:-}" -DFLOW_UT_OUTPUT="$out/ut-verified"
b="$out/build"
cmake -S "$root" -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_CXX_COMPILER="$CXX" -DCMAKE_CXX_STANDARD=23 \
  -DCMAKE_CXX_FLAGS="${flags[*]}" -DCMAKE_CXX_EXTENSIONS=OFF \
  -DCMAKE_CXX_FLAGS_RELWITHDEBINFO="-O1 -g -DNDEBUG" \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DBUILD_TESTING=ON \
  -DFLOW_BUILD_URING=ON -DFLOW_LIBURING_VERSION=2.15 \
  -DFLOW_UT_INCLUDE="$out/ut-verified" -DFLOW_TEST_NAMED_URING=OFF \
  -DFLOW_REPORTER_FETCH_JSON=OFF -DFLOW_TEST_FETCH_PUGIXML=OFF
cp "$b/compile_commands.json" "$ev/"
cmake --build "$b" --parallel 2 --target flow-uring-hybrid-test \
  flow-uring-retirement-test flow-uring-native-test flow-net-test flow-uring-send-test
ctest --test-dir "$b" --show-only=json-v1 > "$ev/catalog.json"
python3 "$script/verdict.py" prepare "$ev" "$COMPILER" "$PROFILE"
status=0
ctest --test-dir "$b" --tests-from-file "$ev/required.txt" --no-tests=error \
  --output-junit "$ev/results.xml" --verbose -j1 2>&1 | tee "$ev/ctest.log" || status=$?
if [[ -f "$b/Testing/Temporary/LastTest.log" ]]; then
  cp "$b/Testing/Temporary/LastTest.log" "$ev/"
fi
python3 "$script/verdict.py" check "$ev" "$COMPILER" "$PROFILE" "$status"
