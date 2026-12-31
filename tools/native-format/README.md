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
The formatter path comes from `FLOW_FORMATTER` or `flow.formatter`
in Git configuration.
`FLOW_FORMAT_BUILD_DIRS` and `FLOW_FORMAT_HEADER_TUS` accept JSON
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

The format CI job downloads `boost/ut.hpp` from Boost.UT commit
`f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c` (Boost Software License 1.0).
CI verifies the header's SHA-256 before building and uses this
same header for the standalone native tests and the formatting preset. It
copies the verified header into the build tree so formatter snapshots can
capture the test compilation context.
The native tests include the real staged-check fixture and partial staging
checks.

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

## Format C and C++ sources

The formatting profile uses Linux x86-64, Bubblewrap, CMake, Ninja, and
the Arch package versions pinned in `tools/format-toolchain.json`. Normal
builds use the existing GCC and Clang presets independently of this profile.

Build [clang-wsl](https://github.com/moeryomenko/clang-wsl) from the signed
commit in the manifest. Verify the commit against the listed maintainer
fingerprint, and install the matching signature-verified Arch packages.
Build with GCC 16.2.1, Wild 0.11.0, Ninja, and the system LLVM 23.1.7 packages.

```sh
LDFLAGS=-fuse-ld=wild cmake -S /path/to/clang-wsl -B /path/to/clang-wsl-build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DLLVM_DIR=/usr/lib/cmake/llvm \
  -DClang_DIR=/usr/lib/cmake/clang
cmake --build /path/to/clang-wsl-build --target clang-wsl-format --parallel 2
formatter=/path/to/clang-wsl-build/clang-wsl-format
cmake -S tools/native-format -B build/native-format -G Ninja \
  -DFLOW_FORMAT_REQUIRE_EXECUTABLE=ON -DBUILD_TESTING=ON \
  -DFLOW_UT_INCLUDE_DIR=/path/to/boost-ut/include \
  -DFLOW_FORMATTER_TEST_EXECUTABLE="$formatter"
cmake --build build/native-format
build/native-format/flow-native-format prepare --clang-dir /usr/lib/cmake/clang
build/native-format/flow-native-format check --formatter "$formatter"
build/native-format/flow-native-format write --formatter "$formatter" examples/hosted.cpp
```

The driver verifies a byte pin from a clean rebuild, the loader and shared
library closure, and the pinned system header inventories. It runs the
verified files from a private read-only filesystem with fixed source and
database paths. It uses no formatter search path or host include fallback.

Use `prepare` to configure the canonical `format` preset and generate the
recipe headers under the worktree lock. Pass the installed Clang 23.1.7
CMake package directory as `--clang-dir`. Use the same lock for any other
cooperating writer of these inputs. Supply `--build-dir` to select an alternate
database, repeating it for standalone builds, and `--recipe-include` if
those builds generate plans in a different directory. During publication
cooperating format checks and writes hold the same worktree lock.
Independent worktrees use separate locks.

By default, the driver selects all tracked `.c`, `.cpp`, `.h`, and `.hpp`
files. For a compile command, identical normalized contexts collapse.
Conflicting commands fail except for `tests/consumer/erased-allocation.cpp`,
which uses the named `flow-erased-test` target. Search path order and
feature flags are significant. Response files and unsupported flags fail
validation. Execution and scope headers use explicit translation units.
Other headers and standalone test sources use the checked-in synthetic
contexts in the driver. Header templates remain outside the input set.

GitHub Actions runs the GCC, Clang and strict formatting jobs on hosted
Ubuntu runners. The GCC and format jobs use a pinned Arch Linux image and
package snapshot.
The format job verifies the signed clang-wsl commit and the rebuilt binary
against the manifest before running the native tests and strict check.
Update the package snapshot in `.github/ci/check.sh` with the manifest.

Strict mode is the default and is required for CI and agent checks. Use
`--allow-wsl-only` for explicitly local runs that permit the upstream
protected-region fallback. The driver labels those runs and forwards
fallback notices. It still rejects parse errors. Use `--jobs` to set the
worker budget, which defaults to two, and `--timeout` for the per-invocation
time limit in seconds.

Check mode writes only private staging inputs. Write mode validates two
formatting passes and compares the bytes before it replaces any source
file. Each replacement preserves permissions. If a replacement fails,
the driver attempts to restore previously replaced inputs. If a process
dies during publication or rollback fails, the worktree Git directory may
contain `flow-format.recovery.json` with paths to the originals,
staged files, and destinations. Review each destination before restoring
its original from the listed backup. Remove the journal and leftover
staging files after recovery, then rerun strict check. Publication is
atomic per file. Editors and build tools outside the lock can observe
intermediate states and must stay idle during publication.

```sh
ctest --test-dir build/native-format --output-on-failure --no-tests=error
```

### Pre-commit formatting

The Beads pre-commit hook also checks staged C and C++ paths. In this
checkout the hook lives under `.beads/hooks`. For a checkout with no
hook path configured, enable the tracked hooks with
`git config --local core.hooksPath .beads/hooks`. Keep any existing
custom hook chain and invoke `cmake -P tools/native-format/launch.cmake` from it.

After preparing the formatting database in this worktree, set the pinned
formatter path for Git hooks:

```sh
git config --local flow.formatter "$formatter"
```

`FLOW_FORMATTER` can override that setting for a single invocation.
The hook checks without writing and blocks commits when staged C or C++
needs formatting. Stage or set aside unstaged changes to tracked C/C++ and
formatter configuration files so the check sees the staged source context.
Commits without staged C or C++ files can run without clang-wsl.

### Queue contexts in format CI

The CI configure step enables both private queue options in the main format
build only. After native preparation, `ci-ut/contexts.sh` builds the two sets
of headers using the Ninja preset. Its main database selects the commit
benchmark (4), count-commit (6), deterministic test and static drivers by
source and object. The raw database still contains the other variants.
Use the filtered databases from the final check in `.github/ci/check.sh`,
including its `--header-tu` mapping for probes.hpp. The raw build/format
database with these options enabled contains conflicting commands.

Run `python3 tests/format/queue-contexts.py` from the root for isolated
regressions with jq, Python 3.10+, a C++23 preprocessor and the pinned
Boost.UT include tree at `build/format-ut/include` (or `--ut-include DIR`).
Use `--cxx g++` to change the default clang++. Add `--database build/format-main-context/compile_commands.json`
after preparing CI inputs to verify the real selection too. Regenerate the
contexts when changing queue.hpp or either generator. No generated header is
a formatting input or part of the installed API.

### Routing contexts in format CI

After installing the product, `ci-ut/contexts.sh` configures the standalone
`tests/execution-v2/routing` consumer in portable C++23 mode. Include
`--build-dir build/format-routing` alongside the four existing databases
when reproducing the strict check. Its Ninja database is consumed directly.
The routing database owns both erased-failure translation units and the
generated header probes. Filter those exact source paths from the main
database before checking ownership. The in-tree completion controls provide
compilable contexts for the negative fixtures. Use their arity control for
`completion-fixture.hpp` and the installed vector-dispatch command for
`vector-test.hpp`.

The installed include tree contains the generated version header. The
registry export header is private to the producer.

Run `python3 tests/format/routing-contexts.py` for isolated regressions.
Add `--prepared` and the same `--build-dir` arguments as the strict check
to verify the actual commands, installed headers and cross-database ownership.

The special database also selects the installed discovery oracle and the
domain fixtures that need Boost.UT. The domain projects generate their
literal expressions and helper header before snapshot capture. For the
shared probe, use the actual identity target so the command comes from
one concrete case. The formatter reads `trace-fixture.hpp` through
`public-domains.cpp` and `oracles/cases.hpp` through the shared probe.
