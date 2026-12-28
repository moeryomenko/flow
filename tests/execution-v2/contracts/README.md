# Execution contract tests

These Boost.UT tests run with the regular execution suite and as independent
installed consumers. The latter also compile one positive control and require
compiler diagnostics for five invalid expressions. A link failure or an
internal compiler error fails the check. The portable C++26 semaphore test
passes an owning permit to a separately compiled C++23 translation unit.

Use the [Flow compiler requirements](../../../docs/api/execution-v2.md) and
the verified Boost.UT include tree prepared by the [CI script](../../../.github/ci/check.sh).
Set `FLOW_UT_INCLUDE` to its absolute path. From a clean checkout run the
following commands to build the producer, install it, and build and test
a separate consumer. Each combination uses its own build directories.

```sh
for compiler in gcc clang; do
  for standard in 23 26; do
    for sanitizer in none address,undefined thread; do
      bash .github/ci/execution-contracts.sh "$compiler" portable "$standard" "$sanitizer"
    done
  done
done
for sanitizer in none address,undefined thread; do
  bash .github/ci/execution-contracts.sh gcc strict 26 "$sanitizer"
  bash .github/ci/execution-contracts.sh clang clang-compat 26 "$sanitizer"
done
```

The manual workflow uses a qualified Linux runner with those tools and
`FLOW_UT_INCLUDE` in its environment. Clang portable uses libstdc++.
Clang compatibility requires libc++ on both sides. The sanitizer runs
instrument the producer and the consumer. A failed runtime launch provides
no race or memory-safety verdict.

For the full suite including profile disagreement, DSO and relocation checks,
run the following in a separate build directory per profile. Use the Clang
preset for Clang and export `CXXFLAGS=-stdlib=libc++` for clang-compat
through configuration, build and test.

```sh
cmake --preset gcc -B build/regression-gcc-portable -DFLOW_ENABLE_EXECUTION=ON \
  -DFLOW_EXECUTION_PROFILE=portable -DFLOW_UT_INCLUDE="$FLOW_UT_INCLUDE"
cmake --build build/regression-gcc-portable --parallel 4
CMAKE_BUILD_PARALLEL_LEVEL=4 ctest --test-dir build/regression-gcc-portable \
  --no-tests=error --output-on-failure
```
