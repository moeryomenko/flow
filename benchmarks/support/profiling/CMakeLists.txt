cmake_minimum_required(VERSION 4.4)


if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(FlowBenchmarkProfiling LANGUAGES CXX)
  include(CTest)
endif()


if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  return()
endif()


if(NOT TARGET nlohmann_json::nlohmann_json)

  find_package(nlohmann_json 3.12 CONFIG REQUIRED)
endif()

find_package(Threads REQUIRED)


add_library(
  flow_bench_profiling
  STATIC child_process.cpp counters.cpp record.cpp stat.cpp
)
target_compile_features(flow_bench_profiling PUBLIC cxx_std_23)
target_include_directories(
  flow_bench_profiling
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(
  flow_bench_profiling
  PRIVATE nlohmann_json::nlohmann_json Threads::Threads
)
target_compile_options(flow_bench_profiling PRIVATE -Wall -Wextra -Wpedantic)
set_target_properties(
  flow_bench_profiling
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)


if(BUILD_TESTING)
  set(
    FLOW_UT_INCLUDE ""
    CACHE
    PATH "Directory containing the pinned boost/ut.hpp"
  )
  find_path(
    flow_profiling_ut_include boost/ut.hpp
    HINTS "${FLOW_UT_INCLUDE}"
    REQUIRED
  )

  add_executable(flow-bench-profiling-test test.cpp)
  target_include_directories(
    flow-bench-profiling-test
    SYSTEM
    PRIVATE "${flow_profiling_ut_include}"
  )
  target_link_libraries(
    flow-bench-profiling-test
    PRIVATE flow_bench_profiling nlohmann_json::nlohmann_json
  )
  set_target_properties(
    flow-bench-profiling-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
  )
  add_test(NAME flow.bench.profiling COMMAND flow-bench-profiling-test)
  set_tests_properties(flow.bench.profiling PROPERTIES LABELS unit TIMEOUT 20)
endif()
