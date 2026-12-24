# Native Flow formatter


The native executable provides `prepare`, `check`,
`write`, and `staged-check`. Pass `--formatter` with the pinned formatter path and,
when needed, `--build-dir` and `--header-tu HEADER=SOURCE` for compilation
contexts. `--jobs N` controls the formatter concurrency budget and defaults
to two. Each pass finishes before the next one reads the updated snapshot.
Diagnostics are printed in path order.

The `check` and `write` commands accept `--recipe-include DIR` to select
generated recipe inputs inside the worktree. Strict mode is the default.
Use `--allow-wsl-only` for explicit local runs that permit clang-wsl's
protected-region fallback. The driver labels these runs and still fails
on frontend errors. Staged checks use strict mode and their canonical
recipe context.

The tracked pre-commit hook builds the private executable in
`build/native-format-hook` on demand using CMake and Ninja when C/C++ is
staged. This private cache is separate from standalone test builds.
The hook checks staged C and C++ changes with the strict driver.
The formatter path comes from `SCHED_FLOW_FORMATTER` or `schedflow.formatter`
in Git configuration.
`SCHED_FLOW_FORMAT_BUILD_DIRS` and `SCHED_FLOW_FORMAT_HEADER_TUS` accept JSON
arrays of compilation database directories and `HEADER=SOURCE` mappings. An
explicit directory list replaces the default `build/format`, so include that
directory in the list when both default and standalone contexts are needed.
The index must not be modified concurrently with the hook.

In a checkout containing the shared process helper under
`benchmarks/support/profiling`, build the private tool without enabling tests:

```sh
cmake -S tools/native-format -B build/native-format -DBUILD_TESTING=OFF
cmake --build build/native-format --target flow-native-format
```

To run the real formatter fixtures, select an approved compiler explicitly and
provide the pinned Boost.UT headers and formatter. For example:

```sh
cmake -S tools/native-format -B build/native-format-tests -G Ninja \
  -DCMAKE_CXX_COMPILER=clang++ -DBUILD_TESTING=ON \
  -DFLOW_UT_INCLUDE_DIR=/path/to/boost-ut/include \
  -DFLOW_FORMATTER_TEST_EXECUTABLE=/path/to/clang-wsl-format
cmake --build build/native-format-tests
ctest --test-dir build/native-format-tests --output-on-failure
```

Use `-DCMAKE_CXX_COMPILER=g++` in a separate build directory to test GCC.
The formatter validates compiler paths against the pinned toolchain manifest.

`FLOW_PROCESS_SOURCE_DIR` can override the helper location for isolated
development. This standalone build does not alter the installed Flow package.

The private runtime projection uses nlohmann/json 3.12.0 (MIT), OpenSSL Crypto
(Apache-2.0), and zlib (zlib license). CMake first looks for the exact JSON
package; `FLOW_REPORTER_FETCH_JSON=ON` explicitly permits the upstream 3.12.0
release archive, verified against the SHA-256 in `CMakeLists.txt`. OpenSSL and
zlib are supplied by the system through their CMake imported targets. These
dependencies are not part of Flow's installed interface.

The self-hosted format CI runner needs `boost/ut.hpp` from Boost.UT commit
`f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c` (Boost Software License 1.0) on
CMake's include search path. The optional repository variable
`SCHED_FLOW_UT_INCLUDE` selects a directory explicitly. CI verifies the
header's SHA-256 before building and uses this
same header for the standalone native tests and the formatting preset. It
copies the verified header into the build tree so formatter snapshots can
capture the test compilation context.
It also needs the pinned formatter configured by `SCHED_FLOW_FORMATTER`,
CMake, Ninja, Git, a C++23 compiler, OpenSSL Crypto, and zlib. The native
tests include the real staged-check fixture and partial staging checks.

Optional targets can produce several compile commands for the same source.
To construct an explicit context from an actual CMake-generated database, put
an array of source and object-path suffixes in a selection file, for example:

```json
[
  {"file": "/benchmarks/cpu-workloads/replay.cpp",
   "output": "/CMakeFiles/flow-cpu-workloads.dir/replay.cpp.o"}
]
```

Configure the optional project in this checkout with
`CMAKE_EXPORT_COMPILE_COMMANDS=ON`, its documented dependencies, and the
compiler from the formatter toolchain manifest. Then run:

```sh
cmake -DINPUT="$PWD/build/cpu/compile_commands.json" \
  -DSELECTION="$PWD/build/cpu-selection.json" \
  -DOUTPUT="$PWD/build/cpu-context/compile_commands.json" \
  -P tools/native-format/select-database.cmake
```

Each selection must match exactly one entry and each source may appear only
once. The input must include the CMake `output` field. The helper copies the
selected entries without changing commands or flags; it does not configure
projects or obtain dependencies. Repeat for other projects, include these
context directories in `--build-dir`, and use the strict driver to validate
all paths, compiler options and any remaining cross-database ambiguities. All
input databases must be generated in the current checkout; do not reuse
commands from another checkout. Generated headers and dependencies referenced
by the commands must be present in paths the strict snapshot can capture.
