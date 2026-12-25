+++
title = "Build and test Flow"
description = "Prepare the test dependencies, run CTest and keep reports from installed consumers."
weight = 10
+++

Use CMake 4.4 or newer (verified with 4.4.5) and Ninja. The tests exercise the resources in the default configuration. To test
sender pipelines, add `-DFLOW_ENABLE_EXECUTION=ON` at configure time.
Use a fresh build directory when changing profiles.

## Configure dependencies

With `BUILD_TESTING=ON`, the tests require Boost.UT headers,
nlohmann/json 3.12 or newer, and pugixml 1.14 or newer. Install CMake config
packages for nlohmann/json and pugixml and set `FLOW_UT_INCLUDE` to the
folder containing `boost/ut.hpp` when it is not on the default include path.

```sh
cmake --preset gcc -DFLOW_UT_INCLUDE=/path/to/boost-ut/include
```

The tested Boost.UT source is [boost-ext/ut](https://github.com/boost-ext/ut)
commit `f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c` (Boost Software License 1.0). For the optional test-only
fallbacks, set `FLOW_REPORTER_FETCH_JSON=ON` for the upstream
nlohmann/json 3.12.0 release archive (MIT, SHA-256
`42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa`)
and `FLOW_TEST_FETCH_PUGIXML=ON` for the upstream pugixml v1.14 tag archive
(MIT, SHA-256
`610f98375424b5614754a6f34a491adbddaaec074e9044577d965160ec103d2e`).
The exact archive URLs are in the [test configuration](https://github.com/moeryomenko/flow/blob/main/tests/native-evidence/CMakeLists.txt).

For an offline build, install the packages ahead of time, or provide verified,
unpacked sources and prevent FetchContent from contacting the network.

```sh
cmake --preset gcc -DFLOW_UT_INCLUDE=/path/to/boost-ut/include \
  -DFLOW_REPORTER_FETCH_JSON=ON -DFLOW_TEST_FETCH_PUGIXML=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_nlohmann_json=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_pugixml=ON \
  -DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=/path/to/json \
  -DFETCHCONTENT_SOURCE_DIR_PUGIXML=/path/to/pugixml \
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON
```

The supplied source directories must contain the corresponding verified
upstream projects. CMake does not verify a local source-directory override.
The test dependencies are not installed with Flow. Set `BUILD_TESTING=OFF`
to omit the test tools and their dependencies.

Use `clang` in place of `gcc` to select the Clang presets. To run configure,
build, tests and TGZ packaging together, use `cmake --workflow --preset gcc`
or `cmake --workflow --preset clang`. Select alternate toolchains and
generators through a local `CMakeUserPresets.json` or a separate build
directory.

## Run the suite

```sh
cmake --build --preset gcc
ctest --preset gcc
```

See the [component test map](https://github.com/moeryomenko/flow/blob/main/docs/component-tests.md)
for relevant checks. For an execution build, the programs in
[the guides](@/docs/guides/_index.md) use the public sender bindings.
When execution is disabled, some example targets compile the native
regression sources instead.

To compile the standalone programs in [the guides](@/docs/guides/_index.md)
against the quickstart installation, run
`CXX=g++ tools/docs/examples build/quickstart-prefix`. Each program has
a 20-second CTest timeout. Run the five repository examples directly when
`BUILD_TESTING=OFF`. The managed example needs a separate Linux provider build.

## Check package configurations

With a native GCC or Clang Ninja build, use the package label for the whole
configuration matrix. The exact name `flow.package-configurations` selects
only the nonstandard layout. The other seven tests each require a specific
configuration and compiler diagnostic. A failed configure alone cannot pass.

```sh
CMAKE_BUILD_PARALLEL_LEVEL=2 ctest --preset gcc -L '^package$' -j2
ctest --preset gcc -L '^package-negative$' -j2
```

The layout test builds Flow as a fresh subproject with no build type, BULK
disabled and libraries in `nonstandard/libs`. It reuses the outer evidence
runner. The installed consumer still configures, builds and runs separately
against a moved prefix. The regular producer continues to build the tests
and examples. Each rejection has 45 seconds. Each core consumer has 360
seconds. The layout test has 480 seconds including its child, leaving 120
seconds for the producer and orchestration if the child uses its full budget.
These are watchdog limits. Use elapsed times in the reports for comparisons.

## Retain CTest evidence

The installed consumer tests save their configure and build output, available
compile database, CTest registration, JUnit and command exit codes under
`<build>/test-evidence`. To retain reports elsewhere, set
`FLOW_TEST_EVIDENCE_DIR` to an absolute directory outside the temporary
consumer builds. Each test invocation uses its own directory.
If install, configure or build fails before CTest starts, the report records
the reason and marks expected cases as unexecuted in `ctest-not-run.xml`.

To inspect a consumer build, select the relevant tests and read the outer
CTest report alongside the child results. This example includes the
nonstandard installation layout.

```sh
build/gcc/tests/native-evidence/flow-ctest-evidence --build-dir build/gcc \
  --output "$PWD/build/evidence-gcc-core" \
  --filter '^flow[.](installed-consumer|package-configurations([.].*)?)$' \
  --require flow.installed-consumer \
  --require-file tests/package-required.txt
```

Use a fresh output directory for each run. Add one `--require` per mandatory
test or pass a file with one name per line using `--require-file`. For an
explicitly out-of-profile test, pass `--allow-skip NAME REASON`
to retain the skip and its reason in the verdict. The runner checks child
reports independently of the outer CTest exit code.

Flow CI checks that the eight package tests and the regular installed
consumer each appear exactly once in the registration list.
On GCC and Clang, Flow CI retains the registration list, outer JUnit,
CTest logs and selected evidence for seven days. In `phases.tsv`, each row
gives a UTC timestamp, phase and event. An end row includes the process exit
status. If a timeout leaves an unmatched start, check the last nested phase
and its log. The parent test-audit time includes the child phases.
A negative test records a nonzero configure exit and its diagnostic. Read
the outer JUnit for its verdict. It has no child test suite.
