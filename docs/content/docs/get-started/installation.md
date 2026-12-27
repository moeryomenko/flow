+++
title = "Installation and deployment"
description = "Choose a compiler, locate an installed package and deploy the execution registry."
weight = 20
+++

## Check the compiler

Use **CMake 4.4 or later** and Ninja with the checked-in GCC or Clang
presets. The project requires C++23 `std::expected`, exceptions and RTTI.
The configure step probes the selected compiler and library together.
Execution also checks constant evaluation and `__builtin_structured_binding_size`.
Linux execution builds require linker support for `-z nodelete`.

The [execution reference](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md)
records GCC 16.2.1 and Clang 23.1.7 as tested compilers. Other combinations
must pass the same probes. For example, Debian GCC 14.2 lacks the required
builtin. See [profiles](@/docs/compatibility/profiles.md) before selecting C++26.

## Select a Linux linker

The `gcc` and `clang` presets keep the compiler's default linker. To choose
a linker for this build, install it on PATH and select one of these presets.

| Compiler | mold (`ld.mold`) | Wild (`wild`, `ld.wild`) |
|---|---|---|
| GCC | `gcc-mold` | `gcc-wild` |
| Clang | `clang-mold` | `clang-wild` |

For example, with GCC 16.2 and mold installed, run the following commands
from the repository root.

```sh
cmake --preset gcc-mold -DBUILD_TESTING=OFF
cmake --build --preset gcc-mold
cmake --install build/gcc-mold --prefix "$PWD/build/mold-prefix"
```

Each preset uses a separate `build/<preset>` directory. For a full workflow
use a fresh directory, install nlohmann_json 3.12+ and pugixml 1.14+, and
point `CMAKE_INCLUDE_PATH` at the directory containing `boost/ut.hpp`.
Run `cmake --workflow --preset clang-wild` to configure, build, test and
create a TGZ. Use a compiler that supports the selected linker. A missing
linker is an error. An external application chooses its own linker when
consuming the package. Flow's installed-consumer tests explicitly forward
the producer's choice for compatibility testing.

See the [Linux linker checks](https://github.com/moeryomenko/flow/blob/main/tools/linkers/README.md)
for explicit GNU ld.bfd controls, LTO plugins and sanitizer runtimes.

## Install only resources

If you use memory, graph storage or portable I/O without sender pipelines,
you can build a smaller package with a separate prefix.

```sh
cmake --preset gcc -B build/resources -DBUILD_TESTING=OFF \
  -DFLOW_ENABLE_EXECUTION=OFF
cmake --build build/resources
cmake --install build/resources --prefix "$PWD/build/resources-prefix"
```

For the pipeline examples use the [quickstart](@/docs/get-started/quickstart.md)
instead. For Clang, use the `clang` preset, a fresh build directory and
the corresponding compiler for your application.

## Locate the package

Pass the install prefix as `CMAKE_PREFIX_PATH`. If the library is in
a nonstandard directory, pass `-Dflow_DIR=/path/to/lib/cmake/flow`
pointing to the directory that holds `flow-config.cmake`. After moving
the prefix, configure a fresh consumer build. Check the
[installed manifests](@/docs/get-started/components.md#inspect-the-installation)
when a component is missing.

For a header-only resource consumer, request `core` and link `flow::core`.
It propagates C++23, include paths and Threads. The producer's toolchain
manifest records the checks for each configured build type. The consumer
chooses its own compiler and optimization flags.

```cmake
find_package(flow CONFIG REQUIRED COMPONENTS core)
target_link_libraries(app PRIVATE flow::core)
```

## Ship the registry

{% <devlab.callout type="warning" title="Static archives still use a shared registry"> %}
Every execution consumer needs the matching shared profile registry, even
if all of its operations run inline. Ship the versioned library and SONAME
link together. Rebuild consumers and plugins when changing profiles.
{% </devlab.callout> %}

For a Linux application with the registry in `lib`, use a loader configuration
or a RUNPATH of `$ORIGIN/../lib` for executables in `bin` and `$ORIGIN/..`
for plugins in `lib/plugins`. An executable's RUNPATH does not cover indirect
plugin dependencies. Adapt these paths to the actual installation layout.
Flow makes no promise of a stable ABI across different C++ toolchains.

[Profile lifetime and plugins](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#profile-selection-and-plugin-lifetime) · [Deployment problems](@/docs/get-started/troubleshooting.md)
