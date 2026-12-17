set(execution_default_profile "portable")
if(SCHED_FLOW_ENABLE_CLANG_EXECUTION_COMPAT)
  set(execution_default_profile "clang-compat")
endif()
set(SCHED_FLOW_EXECUTION_PROFILE "${execution_default_profile}" CACHE STRING
  "Execution semantics: portable, strict, or clang-compat")
set_property(CACHE SCHED_FLOW_EXECUTION_PROFILE PROPERTY STRINGS portable strict clang-compat)
if(NOT SCHED_FLOW_EXECUTION_PROFILE MATCHES "^(portable|strict|clang-compat)$")
  message(FATAL_ERROR "Unknown SCHED_FLOW_EXECUTION_PROFILE: ${SCHED_FLOW_EXECUTION_PROFILE}")
endif()
set(execution_libcxx_policies OFF)
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND
   CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU" AND
   SCHED_FLOW_STANDARD_LIBRARY STREQUAL "libc++")
  set(execution_libcxx_policies ON)
endif()
if((SCHED_FLOW_ENABLE_CLANG_EXECUTION_COMPAT OR
    SCHED_FLOW_EXECUTION_PROFILE STREQUAL "clang-compat") AND
   NOT execution_libcxx_policies)
  message(FATAL_ERROR "The Clang compatibility profile requires Clang with libc++.")
endif()

set(execution_probe_compile_options)
set(execution_probe_link_options)
if(execution_libcxx_policies)
  list(APPEND execution_probe_compile_options -fexperimental-library)
  set(execution_probe_link_options LINK_OPTIONS -fexperimental-library)
endif()

try_compile(execution_foundations
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/constexpr.cpp"
  COMPILE_DEFINITIONS ${execution_probe_compile_options}
  ${execution_probe_link_options}
  CMAKE_FLAGS "-DCMAKE_CXX_SCAN_FOR_MODULES=OFF" "-DCMAKE_CXX_MODULE_STD=OFF"
    "-DINCLUDE_DIRECTORIES:STRING=${PROJECT_SOURCE_DIR}/include"
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
  LOG_DESCRIPTION "Check C++23 execution foundations"
  OUTPUT_VARIABLE execution_probe_output NO_CACHE)
if(NOT execution_foundations)
  message(FATAL_ERROR "C++23 execution foundations failed:\n${execution_probe_output}")
endif()

set(execution_standard 23)
set(execution_profile_definitions)
if(NOT SCHED_FLOW_EXECUTION_PROFILE STREQUAL "portable")
  if(NOT "cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
    message(FATAL_ERROR "The selected execution profile requires C++26 support.")
  endif()
  set(execution_standard 26)
  list(APPEND execution_profile_definitions SCHED_FLOW_EXECUTION_CXX26_PACKS=1)
  if(SCHED_FLOW_EXECUTION_PROFILE STREQUAL "strict")
    list(APPEND execution_profile_definitions SCHED_FLOW_EXECUTION_STRICT_CXX26=1)
    list(APPEND execution_probe_compile_options -DSCHED_FLOW_EXECUTION_STRICT_CXX26=1
      -DSCHED_FLOW_CHECK_CONSTEXPR=1)
  endif()
  list(APPEND execution_probe_compile_options -DSCHED_FLOW_EXECUTION_CXX26_PACKS=1)
  try_compile(execution_extended_foundations
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/constexpr.cpp"
    COMPILE_DEFINITIONS ${execution_probe_compile_options}
    ${execution_probe_link_options}
    CMAKE_FLAGS "-DCMAKE_CXX_SCAN_FOR_MODULES=OFF" "-DCMAKE_CXX_MODULE_STD=OFF"
      "-DINCLUDE_DIRECTORIES:STRING=${PROJECT_SOURCE_DIR}/include"
    CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    LOG_DESCRIPTION "Check C++26 execution profile capabilities"
    OUTPUT_VARIABLE execution_extended_probe_output NO_CACHE)
  if(NOT execution_extended_foundations)
    message(FATAL_ERROR "C++26 execution profile capabilities failed:\n${execution_extended_probe_output}")
  endif()
endif()

find_package(Threads REQUIRED)

include(GenerateExportHeader)
add_library(sched-flow-execution-profile-registry SHARED profile-registry.cpp)
set_target_properties(sched-flow-execution-profile-registry PROPERTIES
  EXPORT_NAME _execution_profile_registry CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON
  CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
  VERSION "${PROJECT_VERSION}" SOVERSION "${PROJECT_VERSION_MAJOR}")
# Retain the registry selection across complete plugin unload/reload on ELF.
# Pin only the small registry, not execution plugins or their operation states.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  include(CheckLinkerFlag)
  check_linker_flag(CXX "LINKER:-z,nodelete" execution_registry_nodelete)
  if(NOT execution_registry_nodelete)
    message(FATAL_ERROR "The Linux execution profile registry requires -z nodelete.")
  endif()
  target_link_options(sched-flow-execution-profile-registry PRIVATE "LINKER:-z,nodelete")
endif()
target_compile_features(sched-flow-execution-profile-registry PRIVATE cxx_std_23)
target_compile_options(sched-flow-execution-profile-registry PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
generate_export_header(sched-flow-execution-profile-registry
  BASE_NAME SCHED_FLOW_EXECUTION_PROFILE_REGISTRY
  EXPORT_FILE_NAME "${CMAKE_CURRENT_BINARY_DIR}/execution-registry-export.hpp")
target_include_directories(sched-flow-execution-profile-registry PRIVATE
  "${CMAKE_CURRENT_BINARY_DIR}")

add_library(sched-flow-execution STATIC parallel-scheduler.cpp parallel-pool.cpp profile-guard.cpp)
add_library(sched_flow::execution ALIAS sched-flow-execution)
set_property(TARGET sched-flow-execution PROPERTY
  INTERFACE_SCHED_FLOW_EXECUTION_PROFILE "${SCHED_FLOW_EXECUTION_PROFILE}")
set_property(TARGET sched-flow-execution APPEND PROPERTY
  COMPATIBLE_INTERFACE_STRING SCHED_FLOW_EXECUTION_PROFILE)
set_target_properties(sched-flow-execution PROPERTIES
  EXPORT_NAME execution CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON POSITION_INDEPENDENT_CODE ON)
target_include_directories(sched-flow-execution PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(sched-flow-execution
  PUBLIC cxx_std_23 PRIVATE cxx_std_${execution_standard})
if(execution_profile_definitions)
  target_compile_definitions(sched-flow-execution PUBLIC ${execution_profile_definitions})
endif()
if(execution_libcxx_policies)
  target_compile_options(sched-flow-execution PUBLIC
    "$<$<COMPILE_LANGUAGE:CXX>:-fexperimental-library>")
  target_link_options(sched-flow-execution PUBLIC
    "$<$<LINK_LANGUAGE:CXX>:-fexperimental-library>")
endif()
target_compile_options(sched-flow-execution PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
target_link_libraries(sched-flow-execution
  PUBLIC Threads::Threads
  PRIVATE sched_flow::hosted sched-flow-execution-profile-registry)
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
