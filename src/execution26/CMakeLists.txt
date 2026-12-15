if(NOT "cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
  message(FATAL_ERROR
    "SCHED_FLOW_ENABLE_EXECUTION26 requires a compiler with CMake C++26 support.")
endif()

try_compile(execution26_foundations
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/constexpr.cpp"
  COMPILE_DEFINITIONS -DSCHED_FLOW_CHECK_CONSTEXPR
  CMAKE_FLAGS "-DCMAKE_CXX_SCAN_FOR_MODULES=OFF" "-DCMAKE_CXX_MODULE_STD=OFF"
  CXX_STANDARD 26
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  LOG_DESCRIPTION "Check the execution26 compiler and standard library foundations"
  OUTPUT_VARIABLE execution26_probe_output
  NO_CACHE
)
if(NOT execution26_foundations)
  message(FATAL_ERROR
    "SCHED_FLOW_ENABLE_EXECUTION26 requires C++26 constexpr throwing and "
    "catching of a std::exception-derived type with the selected standard "
    "library, structured binding packs, execution policies from <execution>, "
    "exceptions and RTTI.\n${execution26_probe_output}")
endif()

find_package(Threads REQUIRED)

add_library(sched-flow-execution26 STATIC parallel-scheduler.cpp)
add_library(sched_flow::execution26 ALIAS sched-flow-execution26)
set_target_properties(sched-flow-execution26 PROPERTIES
  EXPORT_NAME execution26 CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON POSITION_INDEPENDENT_CODE ON)
target_compile_features(sched-flow-execution26 PRIVATE cxx_std_23 INTERFACE cxx_std_26)
target_compile_options(sched-flow-execution26 PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
target_link_libraries(sched-flow-execution26 PUBLIC Threads::Threads)
target_sources(sched-flow-execution26
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS "${PROJECT_SOURCE_DIR}/include"
    FILES
      "${PROJECT_SOURCE_DIR}/include/sched-flow/execution26.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/algorithms.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/awaitable-connect.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/awaitable-types.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/awaitable.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/bulk.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/domains.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/expression.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/fan-in.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/let.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/loop.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/operations.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/parallel-backend.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/parallel-scheduler.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/protocol.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/queries.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/scheduler.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/scheduler-bulk.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/scope.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/spawn.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/stop-binding.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/task-scheduler.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/task.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/transitions.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/variants.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/wait.hpp"
)

add_library(sched-flow-execution26-hosted INTERFACE)
add_library(sched_flow::execution26_hosted ALIAS sched-flow-execution26-hosted)
set_target_properties(sched-flow-execution26-hosted PROPERTIES EXPORT_NAME execution26_hosted)
target_link_libraries(sched-flow-execution26-hosted
  INTERFACE sched_flow::execution26 sched_flow::hosted)
target_sources(sched-flow-execution26-hosted
  INTERFACE
    FILE_SET HEADERS
    BASE_DIRS "${PROJECT_SOURCE_DIR}/include"
    FILES
      "${PROJECT_SOURCE_DIR}/include/sched-flow/detail/execution26/native-poll.hpp"
      "${PROJECT_SOURCE_DIR}/include/sched-flow/execution26/hosted.hpp"
)

if(TARGET sched_flow::runtime)
  add_library(sched-flow-execution26-runtime INTERFACE)
  add_library(sched_flow::execution26_runtime ALIAS sched-flow-execution26-runtime)
  set_target_properties(sched-flow-execution26-runtime PROPERTIES EXPORT_NAME execution26_runtime)
  target_link_libraries(sched-flow-execution26-runtime
    INTERFACE sched_flow::execution26_hosted sched_flow::runtime)
  target_sources(sched-flow-execution26-runtime
    INTERFACE
      FILE_SET HEADERS
      BASE_DIRS "${PROJECT_SOURCE_DIR}/include"
      FILES "${PROJECT_SOURCE_DIR}/include/sched-flow/execution26/runtime.hpp"
  )
endif()
