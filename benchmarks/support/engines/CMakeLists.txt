cmake_minimum_required(VERSION 4.4)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(flow_benchmark_engines LANGUAGES CXX)
  include(CTest)
endif()

include(FetchContent)
find_package(benchmark 1.9.4 EXACT CONFIG QUIET)

if(NOT TARGET benchmark::benchmark)
  set(BENCHMARK_ENABLE_TESTING OFF)
  set(BENCHMARK_ENABLE_GTEST_TESTS OFF)
  set(BENCHMARK_ENABLE_INSTALL OFF)
  FetchContent_Declare(
    googlebenchmark
    URL https://github.com/google/benchmark/archive/refs/tags/v1.9.4.tar.gz
    URL_HASH
    SHA256=b334658edd35efcf06a99d9be21e4e93e092bd5f95074c1673d5c8705d95c104
    EXCLUDE_FROM_ALL
    SYSTEM
  )

  # Archive sources nested in Flow must not inherit Flow's Git version.
  function(flow_bench_make_google_available)
    set(CMAKE_DISABLE_FIND_PACKAGE_Git TRUE)
    set(GIT_EXECUTABLE "")
    FetchContent_MakeAvailable(googlebenchmark)
  endfunction()

  flow_bench_make_google_available()

  # Clang 23 diagnoses upstream __COUNTER__ under its own -pedantic-errors.
  if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 23)
    target_compile_options(benchmark PRIVATE -Wno-error=c2y-extensions)
  endif()
endif()

find_package(nanobench 4.3.11 EXACT CONFIG QUIET)

if(TARGET nanobench::nanobench)
  add_library(flow_bench_nanobench INTERFACE)
  target_link_libraries(flow_bench_nanobench INTERFACE nanobench::nanobench)
else()
  FetchContent_Declare(
    nanobench
    URL https://github.com/martinus/nanobench/archive/refs/tags/v4.3.11.tar.gz
    URL_HASH
    SHA256=53a5a913fa695c23546661bf2cd22b299e10a3e994d9ed97daf89b5cada0da70
    SOURCE_SUBDIR no-cmake-project
  )

  FetchContent_MakeAvailable(nanobench)
  add_library(flow_bench_nanobench STATIC nanobench.cpp)
  target_include_directories(
    flow_bench_nanobench
    PUBLIC "${nanobench_SOURCE_DIR}/src/include"
  )

  target_compile_features(flow_bench_nanobench PUBLIC cxx_std_23)
  set_target_properties(flow_bench_nanobench PROPERTIES CXX_EXTENSIONS OFF)
endif()

add_library(flow_bench_engines STATIC engines.cpp)

target_include_directories(
  flow_bench_engines
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(
  flow_bench_engines
  PUBLIC flow_bench_nanobench benchmark::benchmark
)

target_compile_features(flow_bench_engines PUBLIC cxx_std_23)
set_target_properties(flow_bench_engines PROPERTIES CXX_EXTENSIONS OFF)

add_executable(flow_bench_engines_example example.cpp)
target_link_libraries(flow_bench_engines_example PRIVATE flow_bench_engines)
set_target_properties(flow_bench_engines_example PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
  set(
    FLOW_BENCH_UT_INCLUDE_DIR ""
    CACHE
    PATH "Directory containing boost/ut.hpp"
  )

  if(NOT FLOW_BENCH_UT_INCLUDE_DIR)
    set(FLOW_BENCH_UT_INCLUDE_DIR "${FLOW_UT_INCLUDE}")
  endif()

  if(NOT EXISTS "${FLOW_BENCH_UT_INCLUDE_DIR}/boost/ut.hpp")
    message(
      FATAL_ERROR
      "Set FLOW_UT_INCLUDE or FLOW_BENCH_UT_INCLUDE_DIR to the boost-ext/ut include directory"
    )
  endif()

  add_executable(flow_bench_engines_tests tests.cpp)
  target_include_directories(
    flow_bench_engines_tests
    PRIVATE "${FLOW_BENCH_UT_INCLUDE_DIR}"
  )
  target_link_libraries(flow_bench_engines_tests PRIVATE flow_bench_engines)
  set_target_properties(flow_bench_engines_tests PROPERTIES CXX_EXTENSIONS OFF)
  add_test(NAME flow_bench_engines COMMAND flow_bench_engines_tests)
  set_tests_properties(flow_bench_engines PROPERTIES LABELS unit TIMEOUT 60)

  add_executable(flow_bench_engines_failure_probe failure_probe.cpp)
  target_include_directories(
    flow_bench_engines_failure_probe
    PRIVATE "${FLOW_BENCH_UT_INCLUDE_DIR}"
  )
  target_compile_features(flow_bench_engines_failure_probe PRIVATE cxx_std_23)
  set_target_properties(
    flow_bench_engines_failure_probe
    PROPERTIES
    CXX_EXTENSIONS
    OFF
  )
  add_test(
    NAME flow_bench_engines_failure_probe
    COMMAND flow_bench_engines_failure_probe
  )
  set_tests_properties(
    flow_bench_engines_failure_probe
    PROPERTIES
    LABELS unit
    TIMEOUT
    10
    WILL_FAIL
    TRUE
  )
endif()
