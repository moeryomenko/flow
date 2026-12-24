cmake_minimum_required(VERSION 4.4)
project(FlowBenchmarkTools LANGUAGES CXX)

option(SCHED_FLOW_BUILD_BENCHMARKS "Build the private Flow benchmark CLI" OFF)

if(SCHED_FLOW_BUILD_BENCHMARKS)

  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The native Flow benchmark CLI requires Linux.")
  endif()

  if(NOT TARGET flow::core)

    find_package(flow CONFIG REQUIRED COMPONENTS hosted)
  endif()

  if(PROJECT_IS_TOP_LEVEL)
    include(CTest)
  endif()

  add_subdirectory(support/reporter)

  add_subdirectory(support/engines)

  add_subdirectory(support/profiling)

  add_subdirectory(support/cli)
endif()


if(CMAKE_SYSTEM_NAME STREQUAL "Linux")

  add_executable(flow-host-probe host-probe.cpp)

  add_executable(flow-perf-counter perf-counter.cpp)
  foreach(tool IN ITEMS flow-host-probe flow-perf-counter)
    target_compile_features(${tool} PRIVATE cxx_std_23)
    set_target_properties(
      ${tool}
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
      COMPILE_WARNING_AS_ERROR
      ON
    )
    target_compile_options(${tool} PRIVATE -Wall -Wextra -Wpedantic)
  endforeach()
endif()
