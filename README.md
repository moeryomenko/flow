# Flow

Flow provides C++23 scheduling resources and a sender/receiver
API with C++23 and qualified C++26 profiles. Configure with `-DSCHED_FLOW_ENABLE_EXECUTION=ON` and link
`flow::execution` to use the following pipeline.

```cpp
#include <flow/execution.hpp>
#include <tuple>

namespace ex = flow::execution;

int main() {
  auto answer = ex::sync_wait(
      ex::just(21) | ex::then([](int n) noexcept { return 2 * n; }));
  return answer && std::get<0>(*answer) == 42 ? 0 : 1;
}
```

See [execution and migration](docs/api/execution.md) and the
[qualification limits](docs/api/execution-v2-inventory.md).

## Build, test, and install

Use CMake 4.4 or newer (the verified 4.4 patch release is 4.4.5), Ninja, and
a GCC or Clang toolchain with C++23 `std::expected`, exceptions, and RTTI.
The configure probe also checks the C++23 headers and internal wait probe.
The optional PERF-OBS-02 suite and legacy development tools still require
Python 3.10 or newer.

```sh
cmake --preset gcc
cmake --build --preset gcc
ctest --preset gcc
cmake --install build/gcc --prefix "$PWD/build/prefix"
```

With `BUILD_TESTING=ON`, the native evidence tests require Boost.UT headers,
nlohmann/json 3.12 or newer, and pugixml 1.14 or newer. Install CMake config
packages for nlohmann/json and pugixml and set `FLOW_UT_INCLUDE` to the
folder containing `boost/ut.hpp` when it is not on the default include path:

```sh
cmake --preset gcc -DFLOW_UT_INCLUDE=/path/to/boost-ut/include
```

The tested Boost.UT source is [boost-ext/ut](https://github.com/boost-ext/ut)
commit `f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c` (Boost Software License 1.0). The test-only
fallbacks are opt-in: set `FLOW_REPORTER_FETCH_JSON=ON` for the upstream
nlohmann/json 3.12.0 release archive (MIT, SHA-256
`42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa`)
and `FLOW_TEST_FETCH_PUGIXML=ON` for the upstream pugixml v1.14 tag archive
(MIT, SHA-256
`610f98375424b5614754a6f34a491adbddaaec074e9044577d965160ec103d2e`).
The exact archive URLs are in `tests/native-evidence/CMakeLists.txt`.

For an offline build, install the packages ahead of time, or provide verified,
unpacked sources and prevent FetchContent from contacting the network:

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

The [optional Clang recipe analyzer](docs/compiler.md) generates checked
flow and built-in kernel descriptions from annotated C++23.

### Retain CTest evidence

The installed consumer tests save their configure and build output, available
compile database, CTest registration, JUnit and command exit codes under
`<build>/test-evidence`. To retain reports elsewhere, set
`SCHED_FLOW_TEST_EVIDENCE_DIR` to an absolute directory outside the temporary
consumer builds. Each test invocation uses its own directory.
If install, configure or build fails before CTest starts, the report records
the reason and marks expected cases as unexecuted in `ctest-not-run.xml`.

For a qualification run, select the expected test names before execution and
audit the outer CTest report and its installed consumers together. For example,
this run checks the core and its nested nonstandard-layout installation.

```sh
build/gcc/tests/native-evidence/flow-ctest-evidence --build-dir build/gcc \
  --output "$PWD/build/evidence-gcc-core" \
  --filter '^flow[.](installed-consumer|package-configurations)$' \
  --require flow.installed-consumer \
  --require flow.package-configurations
```

Use a fresh output directory for each run. Add one `--require` per mandatory
test or pass a file with one name per line using `--require-file`. For an
explicitly out-of-profile test, pass `--allow-skip NAME REASON`
to retain the skip and its reason in the verdict. The runner checks child
reports independently of the outer CTest exit code.

## Format C and C++ sources

The formatting profile uses Python 3.10+, Linux x86-64, Bubblewrap, and
the Arch package versions pinned in `tools/format-toolchain.json`. Normal
builds use the existing GCC and Clang presets independently of this profile.

Build [clang-wsl](https://github.com/moeryomenko/clang-wsl) from the signed
commit in the manifest. Verify the commit against the listed maintainer
fingerprint, and install the matching signature-verified Arch packages.
Build with GCC 16.2.1, Ninja, and the system LLVM 23.1.7 packages.

```sh
cmake -S /path/to/clang-wsl -B /path/to/clang-wsl-build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DLLVM_DIR=/usr/lib/cmake/llvm \
  -DClang_DIR=/usr/lib/cmake/clang
cmake --build /path/to/clang-wsl-build --target clang-wsl-format --parallel 2
formatter=/path/to/clang-wsl-build/clang-wsl-format
python3 tools/format-source.py prepare --clang-dir /usr/lib/cmake/clang
python3 tools/format-source.py check --formatter "$formatter"
python3 tools/format-source.py write --formatter "$formatter" examples/hosted.cpp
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

Provision the CI runner with the same profile and the `sched-flow-format`
label. Set the repository variable `SCHED_FLOW_FORMATTER` to the absolute
path of the pinned formatter on that runner.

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
contain `sched-flow-format.recovery.json` with paths to the originals,
staged files, and destinations. Review each destination before restoring
its original from the listed backup. Remove the journal and leftover
staging files after recovery, then rerun strict check. Publication is
atomic per file. Editors and build tools outside the lock can observe
intermediate states and must stay idle during publication.

```sh
python3 -B -m unittest discover -s tests/format -v
SCHED_FLOW_TEST_FORMATTER="$formatter" python3 -B -m unittest discover -s tests/format -v
```

### Pre-commit formatting

The Beads pre-commit hook also checks staged C and C++ paths. In this
checkout the hook lives under `.beads/hooks`. For a checkout with no
hook path configured, enable the tracked hooks with
`git config --local core.hooksPath .beads/hooks`. Keep any existing
custom hook chain and add `python3 -B tools/pre-commit-format.py` to it.

After preparing the formatting database in this worktree, set the pinned
formatter path for Git hooks:

```sh
git config --local schedflow.formatter "$formatter"
```

`SCHED_FLOW_FORMATTER` can override that setting for a single invocation.
The hook checks without writing and blocks commits when staged C or C++
needs formatting. Stage or set aside unstaged changes to tracked C/C++ and
formatter configuration files so the check sees the staged source context.
Commits without staged C or C++ files can run without clang-wsl.

## Format Python sources

Use Black 25.1.0 with its default style. Install it from PyPI into a
virtual environment and activate that environment before formatting or
committing Python changes. The hook uses the environment's `python3`.

```sh
python3 -m venv /path/to/venv
. /path/to/venv/bin/activate
python3 -m pip install 'black==25.1.0'
```

From the repository root, format all tracked Python files or check them
without writing.

```sh
git ls-files -z -- '*.py' | xargs -0 -n 1 python3 -m black --required-version 25.1.0 --
git ls-files -z -- '*.py' | xargs -0 -n 1 python3 -m black --required-version 25.1.0 --check --
```

The [tracked pre-commit hook](#pre-commit-formatting) checks the staged
contents of changed `.py` files. It leaves the working tree and index
untouched, including on partially staged files. If the check fails, format
the affected files, review the changes, and stage the intended edits again.
Commits without staged Python changes can run without Black.

## Consume the installed package

To migrate from Sched-Flow, update `find_package(sched-flow)` to
`find_package(flow)`, change imported target prefixes from `sched_flow::`
to `flow::`, and change header prefixes from `<sched-flow/…>` to
`<flow/…>`. Configure with a fresh build directory or replace any
`sched-flow_DIR` override with `flow_DIR`. Rebuild consumers and plugins
against the Flow installation. The existing `sched_flow` and
`flow::execution` C++ namespaces, `SCHED_FLOW_*` macros and build options,
and provider ABI carry over.

```cmake
cmake_minimum_required(VERSION 4.4)
project(example LANGUAGES CXX)

find_package(flow CONFIG REQUIRED)
add_executable(example main.cpp)
target_link_libraries(example PRIVATE flow::core)
```

Point `CMAKE_PREFIX_PATH` at the installation prefix when configuring the
consumer. The whole prefix may be moved; configure a fresh consumer with
the new path. If your chosen `CMAKE_INSTALL_LIBDIR` is outside CMake's
standard package search paths, set `flow_DIR` to the installed
directory containing `flow-config.cmake`.
`flow::core` propagates C++23, the public include path, and the CMake
Threads target. It has no compiled objects. You can also request it with
`find_package(flow CONFIG REQUIRED COMPONENTS core)`.

For [first-party execution](docs/api/execution-v2.md), configure with
`-DSCHED_FLOW_ENABLE_EXECUTION=ON`, request the `execution` component,
and link `flow::execution`. Include `<flow/execution.hpp>`
for `flow::execution`.
Request `execution_hosted` and link `flow::execution_hosted` for the
hosted pool and caller-driven loop. For managed flow submission and
the runtime scheduler bindings, request `execution_runtime` and link
`flow::execution_runtime`. A package built without the execution
option provides the C++23 resource components.

The execution archive also needs the shared profile registry at runtime,
even for inline-only consumers. Both installed manifests record
`profile_registry` as `shared`. Ship the matching versioned library and
SONAME link from the installed library directory. On Linux, configure the
loader cache or set relative RUNPATHs in your application package. For
example, with a registry in `lib`, use `$ORIGIN/../lib` for executables in
`bin` and `$ORIGIN/..` for plugins in `lib/plugins`. Adjust for your install
directories. Each plugin needs its own lookup path because the executable's
RUNPATH does not cover indirect dependencies. See the
[profile lifetime rules](docs/api/execution-v2.md#profile-selection-and-plugin-lifetime)
before unloading or replacing plugins.

For caller-backed root storage, request the `memory` component and link
`flow::memory`. For [bounded managed flow frontiers], request the `flow`
component and link `flow::flow`. For [portable I/O values], request the
`io` component and link `flow::io`.
For native [Linux file transfers](docs/api/files.md), build with
`-DSCHED_FLOW_BUILD_URING=ON` and an exact `SCHED_FLOW_LIBURING_VERSION`,
then request the `linux_uring` component and link `flow::linux_uring`.
Startup checks the running system's capabilities. An application can
optionally pin its running kernel's release and build.
The [local IOPOLL VM harness](tests/io/iopoll-vm/README.md) checks polled
direct reads and writes on an emulated NVMe disk.
On Linux x86-64, the same provider build includes the
[managed runtime](docs/api/runtime.md). Request the `runtime` component
and link `flow::runtime` for application-declared FLOW plans,
the FILE → vector → FILE pipeline, and coordinated shutdown.
For [authenticated transport services](docs/api/transport.md), build with
`-DSCHED_FLOW_ENABLE_TRANSPORT=ON` and installed OpenSSL and c-ares. Request
the `transport` component and link `flow::transport`.
The [hosted fixed thread pool] uses the native `hosted` component as its
worker backend.
For [registered vector dispatch](docs/api/cpu.md), request the `cpu`
component and link `flow::cpu`, which uses the same hosted backend.
The `extensions` component contains the existing C++23 forms for
[bounded queues], [environment and cleanup adaptors], and [timers, races, and repetition]. The
optional `bulk` component contains the native [policy-bearing bulk]
extension. Its build option is `SCHED_FLOW_ENABLE_BULK`. See the migration
inventory for execution-facing extensions that still depend on the native
protocol.

`<flow/version.hpp>` defines `SCHED_FLOW_VERSION` as a string and
`SCHED_FLOW_VERSION_MAJOR`, `SCHED_FLOW_VERSION_MINOR`, and
`SCHED_FLOW_VERSION_PATCH` as integer macros. Reading these constants has
no lifetime, threading, or error constraints.

After `find_package`, `flow_FEATURE_MANIFEST` and
`flow_TOOLCHAIN_MANIFEST` give the absolute paths of the installed
JSON manifests. The feature manifest lists installed targets and headers,
and identifies the scheduling profiles and modules actually enabled.
The toolchain manifest describes the producer. Its
C++23, exceptions, and RTTI checks cover the selected build type, including
an empty build type, or every configuration of a multi-config generator.
Consumers use their own toolchain and optimization settings.
No stable cross-compiler C++ ABI is promised.

Tests install the package, move the prefix, and then configure, build and run
an external consumer. This runtime test requires a native toolchain.
First-party tests use `-Wall -Wextra -Wpedantic` with GNU-style drivers and
`/W4` with MSVC-style drivers, with warnings treated as errors.

## License

Flow packages are distributed under the [Apache License 2.0](LICENSE).
Files with separate license notices retain their stated terms.

[stop-token support]: docs/api/stop_token.md
[sender/receiver leaf protocol]: docs/api/execution.md
[environment and cleanup adaptors]: docs/api/cleanup.md
[bounded managed flow frontiers]: docs/api/flow.md
[caller-driven execution resources]: docs/api/hosted.md
[portable I/O values]: docs/api/io.md
[hosted fixed thread pool]: docs/api/hosted.md#fixed-thread-pool
[bounded queues]: docs/api/queue.md
[timers, races, and repetition]: docs/api/time.md
[policy-bearing bulk]: docs/api/bulk.md
