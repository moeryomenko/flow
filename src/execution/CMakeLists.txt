if(NOT "cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
  message(FATAL_ERROR
    "SCHED_FLOW_ENABLE_EXECUTION requires a compiler with CMake C++26 support.")
endif()

set(execution_probe_compile_options -DSCHED_FLOW_CHECK_CONSTEXPR)
set(execution_probe_link_options)
set(execution_probe_requirement
  "requires C++26 constexpr throwing and catching of a std::exception-derived type, structured binding packs, execution policies, exceptions and RTTI")
if(SCHED_FLOW_ENABLE_CLANG_EXECUTION_COMPAT)
  if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
     OR NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU"
     OR NOT SCHED_FLOW_STANDARD_LIBRARY STREQUAL "libc++")
    message(FATAL_ERROR
      "SCHED_FLOW_ENABLE_CLANG_EXECUTION_COMPAT requires Clang with libc++.")
  endif()
  set(execution_probe_compile_options
    -DSCHED_FLOW_EXECUTION_CLANG_COMPAT=1 -fexperimental-library)
  set(execution_probe_link_options LINK_OPTIONS -fexperimental-library)
  set(execution_probe_requirement
    "requires Clang C++26 structured binding packs, libc++ experimental execution policies, type-based signature discovery, exceptions and RTTI")
endif()

try_compile(execution_foundations
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/constexpr.cpp"
  COMPILE_DEFINITIONS ${execution_probe_compile_options}
  ${execution_probe_link_options}
  CMAKE_FLAGS "-DCMAKE_CXX_SCAN_FOR_MODULES=OFF" "-DCMAKE_CXX_MODULE_STD=OFF"
    "-DINCLUDE_DIRECTORIES:STRING=${PROJECT_SOURCE_DIR}/include"
  CXX_STANDARD 26
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  LOG_DESCRIPTION "Check the execution compiler and standard library foundations"
  OUTPUT_VARIABLE execution_probe_output
  NO_CACHE
)
if(NOT execution_foundations)
  message(FATAL_ERROR
    "SCHED_FLOW_ENABLE_EXECUTION ${execution_probe_requirement}.\n${execution_probe_output}")
endif()

find_package(Threads REQUIRED)

add_library(sched-flow-execution STATIC parallel-scheduler.cpp parallel-pool.cpp)
add_library(sched_flow::execution ALIAS sched-flow-execution)
set_target_properties(sched-flow-execution PROPERTIES
  EXPORT_NAME execution CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON POSITION_INDEPENDENT_CODE ON)
target_compile_features(sched-flow-execution PRIVATE cxx_std_23 INTERFACE cxx_std_26)
if(SCHED_FLOW_ENABLE_CLANG_EXECUTION_COMPAT)
  target_compile_definitions(sched-flow-execution INTERFACE SCHED_FLOW_EXECUTION_CLANG_COMPAT=1)
  target_compile_options(sched-flow-execution INTERFACE
    "$<$<COMPILE_LANGUAGE:CXX>:-fexperimental-library>")
  target_link_options(sched-flow-execution INTERFACE
    "$<$<LINK_LANGUAGE:CXX>:-fexperimental-library>")
endif()
target_compile_options(sched-flow-execution PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
target_link_libraries(sched-flow-execution
  PUBLIC Threads::Threads
  PRIVATE sched_flow::hosted)
target_sources(sched-flow-execution
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS "${PROJECT_SOURCE_DIR}/include"
    FILES
      "${PROJECT_SOURCE_DIR}/include/sched-flow/execution.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/execution/memory.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/execution/extensions.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/algorithms.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/awaitable-connect.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/awaitable-types.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/awaitable.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/bulk.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/domains.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/expression.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/fan-in.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/let.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/loop.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/native-poll.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/operations.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/parallel-backend.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/parallel-scheduler.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/protocol.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/queries.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/scheduler.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/scheduler-bulk.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/scope.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/spawn.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/stop-binding.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/task-scheduler.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/task.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/transitions.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/variants.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/wait-assist.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution/wait.hpp"
)

add_library(sched-flow-execution-hosted INTERFACE)
add_library(sched_flow::execution_hosted ALIAS sched-flow-execution-hosted)
set_target_properties(sched-flow-execution-hosted PROPERTIES EXPORT_NAME execution_hosted)
target_link_libraries(sched-flow-execution-hosted
  INTERFACE sched_flow::execution sched_flow::hosted)
target_sources(sched-flow-execution-hosted
  INTERFACE
    FILE_SET HEADERS
    BASE_DIRS "${PROJECT_SOURCE_DIR}/include"
    FILES
      "${PROJECT_SOURCE_DIR}/include/sched-flow/execution/hosted.hpp"
)

if(TARGET sched_flow::runtime)
  add_library(sched-flow-execution-runtime INTERFACE)
  add_library(sched_flow::execution_runtime ALIAS sched-flow-execution-runtime)
  set_target_properties(sched-flow-execution-runtime PROPERTIES EXPORT_NAME execution_runtime)
  target_link_libraries(sched-flow-execution-runtime
    INTERFACE sched_flow::execution_hosted sched_flow::runtime)
  target_sources(sched-flow-execution-runtime
    INTERFACE
      FILE_SET HEADERS
      BASE_DIRS "${PROJECT_SOURCE_DIR}/include"
      FILES "${PROJECT_SOURCE_DIR}/include/sched-flow/execution/runtime.hpp"
  )
endif()
