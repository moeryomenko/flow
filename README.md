# Flow

Flow is a C++23 library for scheduling work and managing the resources it uses.
Its opt-in sender/receiver API lets you compose operations, choose where
they run and handle success, errors and cancellation.

[Documentation](https://moeryomenko.github.io/flow/) ·
[Quickstart](https://moeryomenko.github.io/flow/docs/get-started/quickstart/) ·
[Examples](https://moeryomenko.github.io/flow/docs/guides/) ·
[API](https://moeryomenko.github.io/flow/docs/api/) ·
[Migration](https://moeryomenko.github.io/flow/docs/compatibility/migration/)

## A first pipeline

This [example](examples/execution.cpp) starts with 20, adds one and doubles
the result. `sync_wait` starts the work and waits for the value.

<!-- source: examples/execution.cpp -->

```cpp
#include <flow/execution.hpp>

#include <tuple>
#include <utility>

int main() {
  namespace ex = flow::execution;

  auto increment = ex::then([](int v) noexcept { return v + 1; });
  auto twice = ex::then([](int v) noexcept { return 2 * v; });
  auto work = ex::just(20) | (increment | twice);
  auto result = flow::execution::sync_wait(std::move(work));

  return result && std::get<0>(*result) == 42 ? 0 : 1;
}
```

## Build and install

On Linux, use CMake 4.4+, Ninja and a [compatible compiler](docs/content/docs/get-started/installation.md)
with C++23 `std::expected`, exceptions and RTTI. Run these commands from
the repository root. Enable execution explicitly for this example.

```sh
cmake --preset gcc -B build/quickstart -DBUILD_TESTING=OFF \
  -DFLOW_ENABLE_EXECUTION=ON -DFLOW_EXECUTION_PROFILE=portable
cmake --build build/quickstart
cmake --install build/quickstart --prefix "$PWD/build/quickstart-prefix"
mkdir -p build/demo-src
cp examples/execution.cpp build/demo-src/main.cpp
```

## Use the installed package

Save this as `build/demo-src/CMakeLists.txt`.

```cmake
cmake_minimum_required(VERSION 4.4)
project(flow_demo LANGUAGES CXX)
find_package(flow CONFIG REQUIRED COMPONENTS execution)
add_executable(demo main.cpp)
target_link_libraries(demo PRIVATE flow::execution)
```

```sh
cmake -S build/demo-src -B build/demo -G Ninja -DCMAKE_CXX_COMPILER=g++ \
  -DCMAKE_PREFIX_PATH="$PWD/build/quickstart-prefix"
cmake --build build/demo
./build/demo/demo
```

The program checks that the result is 42 and exits silently with status 0.

[Local docs](docs/README.md) · [Development](docs/content/docs/development/_index.md) ·
[Testing](docs/content/docs/development/testing.md) · [Formatting](tools/native-format/README.md) ·
[Benchmarks](benchmarks/README.md) · [Changelog](CHANGELOG.md)

## License

[Apache License 2.0](LICENSE). Separately licensed files retain their own terms.
