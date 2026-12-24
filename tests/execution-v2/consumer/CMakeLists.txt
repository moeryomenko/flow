cmake_minimum_required(VERSION 4.4)
project(FlowExecutionConsumer LANGUAGES CXX)

set(CMAKE_FIND_USE_PACKAGE_REGISTRY OFF)
set(CMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY OFF)

find_package(
  flow
  CONFIG
  REQUIRED
  COMPONENTS execution execution_hosted
  OPTIONAL_COMPONENTS execution_runtime try_schedule
)

cmake_path(
  IS_PREFIX
  CMAKE_PREFIX_PATH "${flow_DIR}"
  NORMALIZE relocated_package
)
set(
  expected_manifest
  "${CMAKE_PREFIX_PATH}/${producer_libdir}/cmake/flow/features.json"
)

if(NOT relocated_package OR NOT EXISTS "${expected_manifest}")
  message(
    FATAL_ERROR "execution did not resolve from the relocated test install."
  )
endif()

file(READ "${expected_manifest}" features)
string(JSON execution_namespace GET "${features}" execution namespace)

if(NOT execution_namespace STREQUAL "flow::execution")
  message(FATAL_ERROR "Unexpected execution namespace")
endif()
string(JSON execution_enabled GET "${features}" execution enabled)
string(JSON component_count LENGTH "${features}" execution components)
set(components)

if(component_count GREATER 0)
  math(EXPR last_component "${component_count} - 1")

  foreach(index RANGE "${last_component}")
    string(JSON component GET "${features}" execution components "${index}")
    list(APPEND components "${component}")
  endforeach()
endif()
set(expected_components execution execution_hosted)

if(flow_execution_runtime_FOUND)
  list(APPEND expected_components execution_runtime)
endif()
list(SORT components)
list(SORT expected_components)
string(
  JSON legacy_basis
  GET "${features}" partial_modules execution profile_basis
)

if(NOT execution_enabled OR NOT components STREQUAL expected_components OR NOT legacy_basis STREQUAL "R10-NC23")
  message(
    FATAL_ERROR "Unexpected execution capabilities in the installed manifest"
  )
endif()

get_target_property(core_features flow::core INTERFACE_COMPILE_FEATURES)
get_target_property(new_features flow::execution INTERFACE_COMPILE_FEATURES)
get_target_property(new_links flow::execution INTERFACE_LINK_LIBRARIES)
get_target_property(
  hosted_links flow::execution_hosted
  INTERFACE_LINK_LIBRARIES
)
get_target_property(hosted_features flow::hosted INTERFACE_COMPILE_FEATURES)

if(NOT core_features STREQUAL "cxx_std_23" OR NOT new_features STREQUAL "cxx_std_23" OR NOT new_links STREQUAL "Threads::Threads;$<LINK_ONLY:flow::hosted>;$<LINK_ONLY:flow::_execution_profile_registry>" OR "cxx_std_26" IN_LIST hosted_features OR NOT hosted_links STREQUAL "flow::execution;flow::hosted")
  message(FATAL_ERROR "Unexpected profile usage requirements")
endif()

get_target_property(
  execution_definitions flow::execution
  INTERFACE_COMPILE_DEFINITIONS
)
get_target_property(execution_options flow::execution INTERFACE_COMPILE_OPTIONS)
get_target_property(
  execution_link_options flow::execution
  INTERFACE_LINK_OPTIONS
)
file(READ "${flow_TOOLCHAIN_MANIFEST}" execution_toolchain)
string(
  JSON recorded_minimum
  GET
  "${execution_toolchain}"
  compiled_components
  execution
  minimum_cxx_standard
)
string(
  JSON recorded_profile
  GET "${execution_toolchain}" compiled_components execution profile
)
string(
  JSON registry_linkage
  GET "${execution_toolchain}" compiled_components execution profile_registry
)
string(JSON feature_registry GET "${features}" execution profile_registry)

if(NOT registry_linkage STREQUAL "shared" OR NOT feature_registry STREQUAL "shared")
  message(FATAL_ERROR "Execution registry linkage metadata is missing")
endif()
string(JSON feature_profile GET "${features}" execution language_profile)
get_target_property(
  target_profile flow::execution
  INTERFACE_SCHED_FLOW_EXECUTION_PROFILE
)
get_target_property(
  profile_compatibility flow::execution
  COMPATIBLE_INTERFACE_STRING
)

if(NOT target_profile STREQUAL recorded_profile OR NOT "SCHED_FLOW_EXECUTION_PROFILE" IN_LIST profile_compatibility)
  message(FATAL_ERROR "Execution target profile requirement is missing")
endif()

if(recorded_profile STREQUAL "portable")
  set(conflicting_profile strict)
else()
  set(conflicting_profile portable)
endif()
execute_process(
  COMMAND
  "${CMAKE_COMMAND}"
  -S
  "${CMAKE_CURRENT_SOURCE_DIR}/profile-graph"
  -B
  "${CMAKE_CURRENT_BINARY_DIR}/profile-graph"
  "-Dflow_DIR=${flow_DIR}"
  "-Dconflicting_profile=${conflicting_profile}"
  "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
  "-DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}"
  RESULT_VARIABLE graph_result
  OUTPUT_VARIABLE graph_output
  ERROR_VARIABLE graph_error
)

if(graph_result EQUAL 0 OR NOT "${graph_output}\n${graph_error}" MATCHES "INTERFACE_SCHED_FLOW_EXECUTION_PROFILE" OR NOT "${graph_output}\n${graph_error}" MATCHES "not agree with the value of SCHED_FLOW_EXECUTION_PROFILE")
  message(
    FATAL_ERROR
    "Incompatible transitive execution profiles were not diagnosed:\n${graph_output}\n${graph_error}"
  )
endif()

if(NOT recorded_profile STREQUAL feature_profile)
  message(FATAL_ERROR "Execution profile metadata differs between manifests")
endif()

if(recorded_profile STREQUAL "portable" AND NOT recorded_minimum EQUAL 23 OR NOT recorded_profile STREQUAL "portable" AND NOT recorded_minimum EQUAL 26)
  message(FATAL_ERROR "Execution minimum standard differs from the target")
endif()
string(
  JSON signature_profile
  ERROR_VARIABLE signature_profile_error
  GET "${features}" execution signature_discovery
)

if("SCHED_FLOW_EXECUTION_CXX26_PACKS=1" IN_LIST execution_definitions)
  set(execution_consumer_standard 26)

  if("SCHED_FLOW_EXECUTION_STRICT_CXX26=1" IN_LIST execution_definitions)
    if(signature_profile_error STREQUAL "NOTFOUND")
      message(FATAL_ERROR "Strict execution reports incompatible discovery")
    endif()
  elseif(NOT signature_profile STREQUAL "clang-compat")
    message(FATAL_ERROR "C++26 compatibility discovery is missing")
  endif()
else()
  if(NOT signature_profile STREQUAL "type-based")
    message(FATAL_ERROR "Portable execution signature profile is missing")
  endif()
  set(execution_consumer_standard 23)
endif()

if(execution_options MATCHES "-fexperimental-library" AND NOT execution_link_options MATCHES "-fexperimental-library")
  message(FATAL_ERROR "Experimental libc++ compile and link options differ")
endif()

if(execution_consumer_standard EQUAL 26)
  try_compile(
    profile_accepts_cxx23
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/profile-mode.cpp"
    LINK_LIBRARIES flow::execution
    CXX_STANDARD
    23
    CXX_STANDARD_REQUIRED
    ON
    CXX_EXTENSIONS
    OFF
    NO_CACHE
    OUTPUT_VARIABLE profile_mode_report
  )

  if(profile_accepts_cxx23 OR NOT profile_mode_report MATCHES "selected Flow execution profile requires C[+][+]26")
    message(
      FATAL_ERROR
      "C++26 profile must reject a C++23 consumer without upgrading it:\n${profile_mode_report}"
    )
  endif()
endif()

include(CheckCXXSourceCompiles)
set(CMAKE_CXX_STANDARD ${execution_consumer_standard})
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_REQUIRED_LIBRARIES flow::execution_hosted)
check_cxx_source_compiles(
  [=[
  #include <flow/execution/hosted.hpp>
  static_assert(flow::execution::sender<decltype(flow::execution::just(42))>);
  int main() {}
]=]
  unified_header_available
)

if(NOT unified_header_available)
  message(
    FATAL_ERROR
    "The installed unified execution header failed its positive control"
  )
endif()

function(require_retired probe source)
  check_cxx_source_compiles("${source}" "${probe}")

  if(${probe})
    message(FATAL_ERROR "Retired execution API remains available: ${probe}")
  endif()
endfunction()
require_retired(
  old_execution_header
  [=[
  #include <flow/v2/execution.hpp>
  int main() {}
]=]
)
require_retired(
  old_wait_header [=[
  #include <flow/sync_wait.hpp>
  int main() {}
]=]
)
require_retired(
  old_execution_namespace
  [=[
  #include <flow/execution/hosted.hpp>
  int main() { (void)sched_flow::execution::just(42); }
]=]
)
require_retired(
  old_v2_namespace
  [=[
  #include <flow/execution/hosted.hpp>
  int main() { (void)sched_flow::v2::execution::just(42); }
]=]
)
require_retired(
  old_wait_namespace
  [=[
  #include <flow/execution/hosted.hpp>
  int main() { (void)sched_flow::this_thread::sync_wait; }
]=]
)
unset(CMAKE_REQUIRED_LIBRARIES)

enable_testing()

get_target_property(registry_type flow::_execution_profile_registry TYPE)

if(NOT registry_type STREQUAL "SHARED_LIBRARY" OR execution_definitions MATCHES "SCHED_FLOW_EXECUTION_PROFILE_PROBE")
  message(FATAL_ERROR "Invalid installed registry or profile probe usage")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(deployment-check deployment-check.cpp)
  target_compile_features(deployment-check PRIVATE cxx_std_23)
  target_include_directories(
    deployment-check
    SYSTEM
    PRIVATE "${consumer_ut_include}"
  )
  target_link_libraries(deployment-check PRIVATE ${CMAKE_DL_LIBS})
  set_target_properties(
    deployment-check
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
  )
  find_program(readelf NAMES readelf llvm-readelf REQUIRED)

  add_executable(deployment-app profile-mode.cpp)

  add_library(deployment-plugin MODULE deployment.cpp)

  foreach(image IN ITEMS deployment-app deployment-plugin)
    target_link_libraries(${image} PRIVATE flow::execution)
    set_target_properties(${image} PROPERTIES BUILD_WITH_INSTALL_RPATH ON)
  endforeach()
  set_target_properties(
    deployment-app
    PROPERTIES
    INSTALL_RPATH "$ORIGIN/../${producer_libdir}"
  )
  set_target_properties(deployment-plugin PROPERTIES INSTALL_RPATH "$ORIGIN/..")
  add_test(
    NAME execution.consumer.deployment
    COMMAND
    "${CMAKE_COMMAND}"
    -E
    env
    --unset=LD_LIBRARY_PATH
    --unset=LD_PRELOAD
    "$<TARGET_FILE:deployment-check>"
    "${readelf}"
    "${CMAKE_PREFIX_PATH}"
    "${producer_libdir}"
    "$<TARGET_FILE:flow::_execution_profile_registry>"
    "$<TARGET_SONAME_FILE_NAME:flow::_execution_profile_registry>"
    "$<TARGET_FILE:deployment-app>"
    "$<TARGET_FILE:deployment-plugin>"
  )
endif()

foreach(example IN ITEMS pipe scheduling hosted)
  add_executable("example-${example}" "examples/${example}.cpp")
  target_link_libraries("example-${example}" PRIVATE flow::execution_hosted)
  set_target_properties("example-${example}" PROPERTIES CXX_EXTENSIONS OFF)
  add_test(
    NAME "execution.consumer.example-${example}"
    COMMAND "example-${example}"
  )
  set_tests_properties(
    "execution.consumer.example-${example}"
    PROPERTIES
    TIMEOUT
    20
  )
endforeach()

foreach(
  case
  IN
  ITEMS external example parallel parallel-replacement domain-transform
)
  add_executable("${case}" "${case}.cpp")
  target_link_libraries("${case}" PRIVATE flow::execution)
  set_target_properties("${case}" PROPERTIES CXX_EXTENSIONS OFF)
  add_test(NAME "execution.consumer.${case}" COMMAND "${case}")
  set_tests_properties("execution.consumer.${case}" PROPERTIES TIMEOUT 10)
endforeach()

target_sources(parallel-replacement PRIVATE parallel-replacement-scenarios.cpp)

add_executable(hosted-pool hosted-pool.cpp)
target_link_libraries(hosted-pool PRIVATE flow::execution_hosted)
set_target_properties(hosted-pool PROPERTIES CXX_EXTENSIONS OFF)
add_test(NAME execution.consumer.hosted-pool COMMAND hosted-pool)
set_tests_properties(execution.consumer.hosted-pool PROPERTIES TIMEOUT 10)

add_executable(memory-resource memory-resource.cpp)
target_link_libraries(memory-resource PRIVATE flow::execution flow::memory)
set_target_properties(memory-resource PROPERTIES CXX_EXTENSIONS OFF)
add_test(NAME execution.consumer.memory-resource COMMAND memory-resource)
set_tests_properties(execution.consumer.memory-resource PROPERTIES TIMEOUT 10)

add_library(legacy OBJECT legacy.cpp)
target_link_libraries(legacy PRIVATE flow::memory)
set_target_properties(
  legacy
  PROPERTIES
  CXX_STANDARD
  23
  CXX_STANDARD_REQUIRED
  ON
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)

add_executable(mixed mixed.cpp reversed.cpp)
target_link_libraries(mixed PRIVATE legacy flow::memory flow::execution_hosted)
set_target_properties(
  mixed
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)

if(execution_consumer_standard EQUAL 26)
  target_compile_definitions(mixed PRIVATE EXPECT_EXECUTION_CXX26)
endif()

if(execution_consumer_standard EQUAL 23 AND "cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
  add_executable(mixed-cxx26 mixed.cpp reversed.cpp)
  target_link_libraries(
    mixed-cxx26
    PRIVATE legacy flow::memory flow::execution_hosted
  )
  set_target_properties(
    mixed-cxx26
    PROPERTIES
    CXX_STANDARD
    26
    CXX_STANDARD_REQUIRED
    ON
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
  )
  target_compile_definitions(mixed-cxx26 PRIVATE EXPECT_EXECUTION_CXX26)
  add_test(NAME execution.consumer.mixed-cxx26 COMMAND mixed-cxx26)
  set_tests_properties(execution.consumer.mixed-cxx26 PROPERTIES TIMEOUT 10)
endif()

add_test(NAME execution.consumer.mixed COMMAND mixed)
set_tests_properties(execution.consumer.mixed PROPERTIES TIMEOUT 10)

if(flow_execution_runtime_FOUND)
  add_executable(example-managed examples/managed.cpp)
  target_link_libraries(example-managed PRIVATE flow::execution_runtime)
  set_target_properties(example-managed PROPERTIES CXX_EXTENSIONS OFF)
  add_test(NAME execution.consumer.example-managed COMMAND example-managed)
  set_tests_properties(
    execution.consumer.example-managed
    PROPERTIES
    TIMEOUT
    20
    SKIP_RETURN_CODE
    77
  )
  get_target_property(
    runtime_links flow::execution_runtime
    INTERFACE_LINK_LIBRARIES
  )

  if(NOT runtime_links STREQUAL "flow::execution_hosted;flow::runtime")
    message(FATAL_ERROR "Unexpected runtime link interface: ${runtime_links}")
  endif()
  target_link_libraries(legacy PRIVATE flow::runtime)
  target_link_libraries(mixed PRIVATE flow::execution_runtime)
  target_compile_definitions(legacy PRIVATE HAS_NATIVE_RUNTIME)
  target_compile_definitions(mixed PRIVATE HAS_NATIVE_RUNTIME)

  if(TARGET mixed-cxx26)
    target_link_libraries(mixed-cxx26 PRIVATE flow::execution_runtime)
    target_compile_definitions(mixed-cxx26 PRIVATE HAS_NATIVE_RUNTIME)
  endif()
else()
  find_package(flow CONFIG QUIET COMPONENTS execution_runtime)

  if(flow_FOUND OR TARGET flow::execution_runtime)
    message(
      FATAL_ERROR "A required missing execution_runtime component was accepted"
    )
  endif()
endif()

find_package(flow CONFIG REQUIRED COMPONENTS extensions)

add_executable(extensions extensions.cpp)
target_link_libraries(
  extensions
  PRIVATE flow::execution_hosted flow::extensions
)
add_test(NAME execution.consumer.extensions COMMAND extensions)
set_tests_properties(execution.consumer.extensions PROPERTIES TIMEOUT 10)

if(flow_execution_runtime_FOUND)
  add_executable(resources resources.cpp)
  target_link_libraries(resources PRIVATE flow::execution_runtime)
  add_test(NAME execution.consumer.resources COMMAND resources)
  set_tests_properties(execution.consumer.resources PROPERTIES TIMEOUT 10)
endif()

function(check_wait_mandate variant diagnostic)
  try_compile(
    accepted
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/wait-mandates.cpp"
    COMPILE_DEFINITIONS "-D${variant}"
    LINK_LIBRARIES flow::execution
    CXX_STANDARD ${execution_consumer_standard}
    CXX_STANDARD_REQUIRED
    ON
    CXX_EXTENSIONS
    OFF
    NO_CACHE
    OUTPUT_VARIABLE report
  )

  if(diagnostic STREQUAL "")
    if(NOT accepted)
      message(FATAL_ERROR "Wait probe positive control failed\n${report}")
    endif()
  elseif(accepted OR NOT report MATCHES "${diagnostic}" OR report MATCHES "internal compiler error|PLEASE submit a bug report|Stack dump")
    message(
      FATAL_ERROR "Missing wait mandate diagnostic for ${variant}\n${report}"
    )
  endif()
endfunction()

check_wait_mandate(CONTROL "")
check_wait_mandate(NO_VALUE "sync_wait_t invalid value alternatives")
check_wait_mandate(MULTIPLE "sync_wait_t invalid value alternatives")
check_wait_mandate(
  BAD_RESULT "sync_wait_t requires the exact apply_sender result"
)
check_wait_mandate(
  BAD_VARIANT "sync_wait_with_variant_t requires the exact apply_sender result"
)

if(TARGET flow::try_schedule)
  add_executable(signal signal.cpp)
  target_link_libraries(signal PRIVATE flow::execution flow::try_schedule)
  add_test(NAME execution.consumer.signal COMMAND signal)
  set_tests_properties(execution.consumer.signal PROPERTIES TIMEOUT 10)
endif()

function(check_signature_query variant diagnostic)
  try_compile(
    accepted
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/signature-rejection.cpp"
    COMPILE_DEFINITIONS "-D${variant}"
    LINK_LIBRARIES flow::execution
    CXX_STANDARD ${execution_consumer_standard}
    CXX_STANDARD_REQUIRED
    ON
    CXX_EXTENSIONS
    OFF
    NO_CACHE
    OUTPUT_VARIABLE report
  )

  if(diagnostic STREQUAL "")
    if(NOT accepted)
      message(FATAL_ERROR "Signature control failed\n${report}")
    endif()
  elseif(accepted OR NOT report MATCHES "signature-rejection[.]cpp[^\n]*[Ee]rror" OR NOT report MATCHES "${diagnostic}" OR report MATCHES "internal compiler error|PLEASE submit a bug report|Stack dump")
    message(
      FATAL_ERROR "Missing signature diagnostic for ${variant}\n${report}"
    )
  endif()
endfunction()

check_signature_query(CONTROL "")

if(execution_consumer_standard EQUAL 26)
  check_signature_query(
    DIRECT_DEPENDENT
    "dependent_sender_error|signature_discovery_requires_environment"
  )
  check_signature_query(
    DIRECT_MALFORMED "invalid_signatures|signature_discovery_unavailable"
  )
  check_signature_query(
    RELAY_DEPENDENT
    "dependent_sender_error|signature_discovery_requires_environment"
  )
  check_signature_query(
    LOCAL_INITIALIZER
    "dependent_sender_error|signature_discovery_requires_environment"
  )
endif()
check_signature_query(
  INVALID_ALIAS
  "constraint.*completion_signatures_of_t|completion_signatures_of_t.*constraint"
)

function(check_domain_transform name diagnostic)
  try_compile(
    accepted
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/domain-transform-${name}.cpp"
    COMPILE_DEFINITIONS -DSCHED_FLOW_TEST_INVALID_DOMAIN_TRANSFORM
    LINK_LIBRARIES flow::execution
    CXX_STANDARD ${execution_consumer_standard}
    CXX_STANDARD_REQUIRED
    ON
    CXX_EXTENSIONS
    OFF
    NO_CACHE
    OUTPUT_VARIABLE report
  )

  if(accepted OR NOT report MATCHES "${diagnostic}" OR NOT report MATCHES "[.]([ch]pp)[^\n]*[Ee]rror" OR report MATCHES "internal compiler error|PLEASE submit a bug report|Stack dump")
    message(
      FATAL_ERROR
      "Missing domain transformation diagnostic for ${name}\n${report}"
    )
  endif()
endfunction()

check_domain_transform(direct-invalid "no matching|no instance|constraints")
check_domain_transform(user-body "missing_transform_result")
check_domain_transform(user-noexcept "missing_transform_exception")
check_domain_transform(
  indeterminate-mismatch "domains[.]hpp[^\n]*[Ee]rror[^\n]*static.assert"
)
