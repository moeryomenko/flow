find_package(Git QUIET)
set(flow_bench_revision "")
set(flow_bench_dirty "unknown")

if(Git_FOUND)
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" rev-parse
    HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE flow_bench_revision
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE flow_bench_git_result
    ERROR_QUIET
  )

  if(flow_bench_git_result EQUAL 0)
    execute_process(
      COMMAND "${GIT_EXECUTABLE}" status --short --untracked-files=normal
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      OUTPUT_VARIABLE flow_bench_git_status
      OUTPUT_STRIP_TRAILING_WHITESPACE
      RESULT_VARIABLE flow_bench_git_result
      ERROR_QUIET
    )

    if(flow_bench_git_result EQUAL 0)

      if(flow_bench_git_status STREQUAL "")
        set(flow_bench_dirty "false")
      else()
        set(flow_bench_dirty "true")
      endif()
    endif()
  endif()
endif()

set(
  workload_sources
  measure.cpp
  measure.hpp
  cpu-cases.cpp
  cpu-cases.hpp
  io-cases.cpp
  io-cases.hpp
)
set_property(
  DIRECTORY
  APPEND
  PROPERTY
  CMAKE_CONFIGURE_DEPENDS ${workload_sources}
)
set(workload_hashes "")
foreach(source IN LISTS workload_sources)
  file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/${source}" hash)
  string(APPEND workload_hashes "${hash}")
endforeach()
string(SHA256 flow_bench_workload_hash "${workload_hashes}")
configure_file(build_context.hpp.in build_context.hpp @ONLY)

if(NOT TARGET nlohmann_json::nlohmann_json)

  find_package(nlohmann_json 3.12 CONFIG REQUIRED)
endif()

add_executable(flow-bench cli.cpp ${workload_sources})

if(TARGET flow::linux_uring)
  target_link_libraries(flow-bench PRIVATE flow::linux_uring)
  target_compile_definitions(flow-bench PRIVATE FLOW_BENCH_HAS_LINUX_URING)
endif()
target_include_directories(flow-bench PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(
  flow-bench
  PRIVATE
  flow::core
  flow::hosted
  flow::memory
  flow-reporter
  flow_bench_engines
  flow_bench_profiling
  nlohmann_json::nlohmann_json
)
target_compile_features(flow-bench PRIVATE cxx_std_23)
set_target_properties(
  flow-bench
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(flow-bench PRIVATE -Wall -Wextra -Wpedantic)


if(BUILD_TESTING)
  find_path(
    flow_cli_ut_include boost/ut.hpp
    HINTS "${FLOW_UT_INCLUDE}"
    REQUIRED
  )

  add_executable(flow-bench-cli-test test.cpp)
  target_include_directories(
    flow-bench-cli-test
    SYSTEM
    PRIVATE "${flow_cli_ut_include}"
  )
  target_link_libraries(
    flow-bench-cli-test
    PRIVATE flow-reporter flow_bench_profiling nlohmann_json::nlohmann_json
  )
  set_target_properties(
    flow-bench-cli-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
  )
  add_test(
    NAME flow.bench.cli
    COMMAND
    flow-bench-cli-test
    "$<TARGET_FILE:flow-bench>"
    "$<TARGET_FILE:flow-report>"
    "${CMAKE_CURRENT_SOURCE_DIR}/../reporter/examples"
  )
  set_tests_properties(flow.bench.cli PROPERTIES LABELS integration TIMEOUT 30)
endif()
