#!/bin/sh
set -eu

root=$PWD
build=$root/build
prefix=$build/format-product-install
diag_prefix=$build/format-diagnostic-install
json_prefix=$build/format-json-install
ut=$build/format-ut/include

# Build installed packages separately: the format snapshot rejects symlinks.
for variant in product diagnostic; do
  counters=OFF
  install=$prefix
  if [ "$variant" = diagnostic ]; then
    counters=ON
    install=$diag_prefix
  fi
  cmake --preset format -B "$build/format-$variant" \
    -DBUILD_TESTING=OFF -DFLOW_BUILD_BENCHMARKS=OFF \
    -DFLOW_ENABLE_COMPILER=OFF -DFLOW_ENABLE_TRANSPORT=OFF \
    -DFLOW_PERF_OBS_02="$counters" \
    -DCMAKE_CXX_SCAN_FOR_MODULES=OFF -DCMAKE_INSTALL_LIBDIR=lib
  cmake --build "$build/format-$variant" --parallel 2
  cmake --install "$build/format-$variant" --prefix "$install"
done

# The routing contracts belong to a separate installed-package consumer.
# Use its complete database so Clang sees the target's actual usage requirements.
cmake --fresh -S tests/execution-v2/routing -B "$build/format-routing" -G Ninja \
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_CXX_STANDARD=23 \
  -DCMAKE_CXX_SCAN_FOR_MODULES=OFF -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DCMAKE_PREFIX_PATH="$prefix" -DFLOW_UT_INCLUDE="$ut"

# Only the standalone contracts project declares the discovery oracle.
# Generate the domain fixtures without compiling their executables.
for project in contracts domain-expressions domain-expressions/shared-oracles; do
  cmake --fresh -S "tests/execution-v2/$project" \
    -B "$build/format-${project##*/}" -G Ninja \
    -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_CXX_STANDARD=23 \
    -DCMAKE_CXX_SCAN_FOR_MODULES=OFF -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
    -DCMAKE_PREFIX_PATH="$prefix" -DFLOW_EXECUTION_PROFILE=portable \
    -DBOOST_UT_INCLUDE_DIR="$ut"
done
cmake --build "$build/format-domain-expressions" --target \
  oracles/literal-expressions.inc control/flow/detail/execution/nested-transform-expression.hpp
cmake --build "$build/format-shared-oracles" --target generated/oracles/literal.inc

for project in cpu-workloads memory io-workloads pressure-workloads scan; do
  cmake -S "benchmarks/$project" -B "$build/format-standalone/$project" -G Ninja \
    -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
    -DCMAKE_PREFIX_PATH="$prefix;$json_prefix" -DFLOW_UT_INCLUDE="$ut" \
    -DCMAKE_CXX_FLAGS="-isystem $build/format-system/include" \
    -DBUILD_TESTING=ON -DFLOW_MEMORY_SCHEDULER_BENCH=ON \
    -DFLOW_MEMORY_PRESSURE_BENCH=ON -DFLOW_MEMORY_CREDIT_DIAGNOSTIC=ON \
    -DFLOW_MEMORY_ALLOCATOR_REFERENCE=ON \
    -DFLOW_TBB_REFERENCE_VERSION="$(pkg-config --modversion tbb)" \
    -DFLOW_HIGHWAY_REFERENCE_VERSION="$(pkg-config --modversion libhwy)"
done
cmake -S benchmarks/probe-budget -B "$build/format-standalone/probe-budget" -G Ninja \
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DFLOW_PREFIX="$prefix"
cmake -S benchmarks/perf-obs-02 -B "$build/format-standalone/perf-obs-02" -G Ninja \
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DCMAKE_PREFIX_PATH="$diag_prefix;$json_prefix" -DFLOW_UT_INCLUDE="$ut" \
  -DBUILD_TESTING=ON -DPERF_OBS_02_RUNTIME_COUNTERS=ON
# Mirror the installed consumer fixture, keeping the checked source as its TU.
mkdir -p "$build/format-consumer-source"
cp -R tests/execution-v2/consumer/. "$build/format-consumer-source/"
mkdir -p "$build/format-consumer-source/examples"
cp examples/pipe.cpp examples/scheduling.cpp examples/hosted.cpp examples/managed.cpp "$build/format-consumer-source/examples/"
cp examples/execution.cpp "$build/format-consumer-source/example.cpp"
cp tests/execution-v2/parallel-replacement.cpp "$build/format-consumer-source/parallel-replacement-scenarios.cpp"
cp tests/execution-v2/parallel-replacement-scenarios.hpp "$build/format-consumer-source/"
cp tests/execution-v2/parallel-replacement-consumer.cpp "$build/format-consumer-source/parallel-replacement.cpp"
sed -i "s|add_executable(deployment-check deployment-check.cpp)|add_executable(deployment-check \"$root/tests/execution-v2/consumer/deployment-check.cpp\")|" "$build/format-consumer-source/CMakeLists.txt"
cmake -S "$build/format-consumer-source" -B "$build/format-consumer-build" -G Ninja \
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DCMAKE_PREFIX_PATH="$prefix" -Dconsumer_ut_include="$ut" -Dproducer_libdir=lib

mkdir -p "$build/format-main-context" "$build/format-standalone-context" \
  "$build/format-special" "$build/native-format-context"
# The format preset uses Ninja. Request only the generated headers, including
# the deterministic target's custom-command output, before snapshot capture.
cmake --build "$build/format" --target flow-queue-variants \
  tests/queue-protocol/generated/flow/ext/queue.hpp
jq -e --arg root "$root/" -f tools/native-format/ci-ut/main-context.jq \
  "$build/format/compile_commands.json" > "$build/format-main-context/main.json"
# Installed contracts use their relocated command, including both erased TUs.
jq -e --slurpfile routing "$build/format-routing/compile_commands.json" '
  ($routing[0] | map(.file)) as $files
  | map(select(.file as $file | $files | index($file) == null))' \
  "$build/format-main-context/main.json" > "$build/format-main-context/compile_commands.json"

# Use the Flow reference targets when CMake emits several implementations.
# Reject any other ambiguous selection instead of choosing an arbitrary entry.
jq -s --arg root "$root/" --slurpfile main "$build/format-main-context/compile_commands.json" '
  [ .[][] | select(.file | startswith($root + "benchmarks/"))
    | select(.file as $file | [$main[0][] | select(.file == $file)] | length == 0) ]
  | group_by(.file)
  | map(if length == 1 then .[0] else
      (map(select(.output | test("/CMakeFiles/(flow-scheduler-flow|flow-vector-flow|flow-allocator-flow)\\.dir/")))
       | if length == 1 then .[0] else error("ambiguous standalone compile command") end)
    end)' \
  "$build/format-standalone/cpu-workloads/compile_commands.json" \
  "$build/format-standalone/memory/compile_commands.json" \
  "$build/format-standalone/probe-budget/compile_commands.json" \
  "$build/format-standalone/perf-obs-02/compile_commands.json" \
  "$build/format-standalone/io-workloads/compile_commands.json" \
  "$build/format-standalone/pressure-workloads/compile_commands.json" \
  "$build/format-standalone/scan/compile_commands.json" \
  > "$build/format-standalone-context/compile_commands.json"

# Use the actual identity case for the shared probe, which has one command
# per case and mode. Retain the targets' full argument lists.
jq -es --arg root "$root/tests/execution-v2/" '
  def pick($file; $target):
    [ .[][] | select(.file == ($root + $file))
      | select(.output | contains("CMakeFiles/" + $target + ".dir/")) ]
    | if length == 1 then .[0] else error("expected one command for " + $target) end;
  "domain-expressions/" as $domains
  | [
      pick("consumer/deployment-check.cpp"; "deployment-check"),
      pick("contracts/p0-discovery.cpp"; "flow-oracle-discovery"),
      pick($domains + "tests/engine.cpp"; "expression-helper"),
      pick($domains + "tests/literal-capacity.cpp"; "literal-capacity"),
      pick($domains + "tests/public-domains.cpp"; "public-domains"),
      pick($domains + "shared-oracles/tests/probe.cpp"; "flow_actual_identity")
    ]' \
  "$build/format-consumer-build/compile_commands.json" \
  "$build/format-contracts/compile_commands.json" \
  "$build/format-domain-expressions/compile_commands.json" \
  "$build/format-shared-oracles/compile_commands.json" \
  > "$build/format-special/compile_commands.json"

jq --arg root "$root/" \
  '[.[] | select((.file | startswith($root + "tools/native-format/")) or
                  (.file | startswith($root + "tests/format/")))]' \
  "$build/native-format/compile_commands.json" > "$build/native-format-context/compile_commands.json"
