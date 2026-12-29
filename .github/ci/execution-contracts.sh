#!/usr/bin/env bash
# Run from the checkout with a qualified compiler and pinned Boost.UT headers.
set -euo pipefail
preset=$1 profile=$2 standard=$3 sanitizer=$4
: "${FLOW_UT_INCLUDE:?Set FLOW_UT_INCLUDE to the verified Boost.UT include directory}"
case "$preset" in
  gcc) compiler=g++ ;;
  clang) compiler=clang++ ;;
  *) exit 2 ;;
esac
if [[ $profile == clang-compat ]]; then
  export CXXFLAGS="${CXXFLAGS:-} -stdlib=libc++"
fi
build_type=Release
case "$sanitizer" in
  none) ;;
  address,undefined|thread)
    optimization=-O1
    # GCC 16 diagnoses a temporary span in the capacity controller when
    # instrumenting C++26 at -O1. Keep all diagnostics enabled.
    if [[ $preset == gcc && $standard == 26 ]]; then optimization=-O0; fi
    export CXXFLAGS="${CXXFLAGS:-} -fsanitize=$sanitizer -fno-omit-frame-pointer $optimization -g1"
    export UBSAN_OPTIONS=halt_on_error=1
    build_type=""
    ;;
  *) exit 2 ;;
esac
export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-3}
root="$PWD/build/contracts-$preset-$profile-$standard-${sanitizer//,/-}"
prefix="$root/prefix"
"$compiler" --version
options=(-DCMAKE_CXX_STANDARD="$standard" -DCMAKE_CXX_STANDARD_REQUIRED=ON
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DCMAKE_BUILD_TYPE="$build_type" -DFLOW_EXECUTION_PROFILE="$profile"
  -DFLOW_UT_INCLUDE="$FLOW_UT_INCLUDE")
cmake --preset "$preset" -B "$root/producer" -DBUILD_TESTING=OFF \
  -DFLOW_BUILD_URING=ON -DFLOW_LIBURING_VERSION=2.15 -DFLOW_ENABLE_EXECUTION=ON -DCMAKE_INSTALL_PREFIX="$prefix" "${options[@]}"
cmake --build "$root/producer"
cmake --install "$root/producer"
cmake -S tests/execution-v2/contracts -B "$root/consumer" -G Ninja \
  -DCMAKE_CXX_COMPILER="$compiler" -DCMAKE_PREFIX_PATH="$prefix" "${options[@]}"
cmake --build "$root/consumer"
ctest --test-dir "$root/consumer" --show-only=json-v1 > "$root/tests.json"
ctest --test-dir "$root/consumer" --no-tests=error --output-on-failure \
  --output-junit "$root/result.xml"
