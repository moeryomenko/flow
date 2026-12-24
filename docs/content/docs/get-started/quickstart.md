+++
title = "Quickstart"
description = "Install Flow and run your first sender pipeline from an independent CMake project."
weight = 10
+++

Build a program that adds one to 20, doubles the answer and checks that it got 42.
The application will only use the **installed** Flow package.

## 1. Get the sources

Use Linux with Git, Ninja, CMake 4.4 or newer and a recent GCC that passes the
[compiler checks](@/docs/get-started/installation.md). The example uses C++23 with `std::expected`,
exceptions and RTTI.

```sh
git clone https://github.com/moeryomenko/flow.git
cd flow
```

## 2. Install the execution component

```sh
cmake --preset gcc -B build/quickstart -DBUILD_TESTING=OFF \
  -DFLOW_ENABLE_EXECUTION=ON -DFLOW_EXECUTION_PROFILE=portable
cmake --build build/quickstart
cmake --install build/quickstart --prefix "$PWD/build/quickstart-prefix"
```

{% <devlab.callout type="info" title="Why enable execution?"> %}
A default installation provides resource components. Set
`FLOW_ENABLE_EXECUTION=ON` when building Flow to install the sender API.
Turning off tests here keeps their dependencies out of this first build.
{% </devlab.callout> %}

## 3. Create an application

Copy the [first pipeline](@/docs/guides/first-value.md) into a separate source
directory. These commands create both files the application needs.

```sh
mkdir -p build/demo-src
cp examples/execution.cpp build/demo-src/main.cpp
cat > build/demo-src/CMakeLists.txt <<'CMAKE'
cmake_minimum_required(VERSION 4.4)
project(flow_demo LANGUAGES CXX)
find_package(flow CONFIG REQUIRED COMPONENTS execution)
add_executable(demo main.cpp)
target_link_libraries(demo PRIVATE flow::execution)
CMAKE
```

`find_package` selects the execution component. The imported target supplies
the public include directory, C++ requirements and link dependencies.

## 4. Build and run

```sh
cmake -S build/demo-src -B build/demo -G Ninja -DCMAKE_CXX_COMPILER=g++ \
  -DCMAKE_PREFIX_PATH="$PWD/build/quickstart-prefix"
cmake --build build/demo
./build/demo/demo
echo "$?"
```

Expect a single `0` from the shell. The program itself prints nothing.
Try changing 20 to 21 in `build/demo-src/main.cpp` and rebuilding the demo.
It now computes 44, so the existing check returns 1. Restore the original
source to make the check pass again.

[Read the result](@/docs/guides/first-value.md) · [Compose another step](@/docs/guides/pipelines.md) · [Troubleshoot setup](@/docs/get-started/troubleshooting.md)
