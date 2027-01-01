cmake_minimum_required(VERSION 4.4)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  project(FlowContractConsumer LANGUAGES CXX)
  enable_testing()
  find_package(flow CONFIG REQUIRED COMPONENTS execution execution_hosted extensions memory
    PATHS "${CMAKE_PREFIX_PATH}" NO_DEFAULT_PATH)
  include("../../../examples/flow_pipeline.cmake")
  find_path(BOOST_UT_INCLUDE_DIR boost/ut.hpp HINTS "${FLOW_UT_INCLUDE}" REQUIRED)
  if(NOT CMAKE_CXX_STANDARD MATCHES "^(23|26)$")
    message(FATAL_ERROR "Choose CMAKE_CXX_STANDARD=23 or 26")
  endif()
  set(execution_test_standard "${CMAKE_CXX_STANDARD}")
  file(READ "${flow_FEATURE_MANIFEST}" manifest)
  string(JSON profile GET "${manifest}" execution language_profile)
  if(NOT profile STREQUAL FLOW_EXECUTION_PROFILE)
    message(FATAL_ERROR "Unexpected installed execution profile: ${profile}")
  endif()
  string(JSON allocations GET "${manifest}" execution handoff_storage hosted_allocations)
  string(JSON checked GET "${manifest}" execution handoff_storage checked_connection)
  string(JSON retained GET "${manifest}" execution handoff_storage retained_packet_blocks_reuse)
  if(NOT allocations EQUAL 1 OR NOT checked OR NOT retained)
    message(FATAL_ERROR "Unexpected installed handoff storage contract")
  endif()
  string(JSON facilities GET "${manifest}" execution facilities)
  foreach(name IN ITEMS select if_then_else register_probe_pair dispatch_on_vector enable_passive_domain consumption_limits consumption_layout consumption_storage
      admit_on admit_with sequence_sender sequence_sender_tag set_next subscribe sequence_one
      from_next iterate transform_each promise_without_await_transform
      any_sequence_of merge_limits merge merge_each flat_map sequence_env rate_quota
      item_types sequence_traits item_types_of_t get_item_types sequence_sender_in
      sequence_receiver_of sequence_sender_to adapt_each empty_sequence ignore_all_values
      async_commit bounded_transform bounded_reduce bounded_merge bounded_merge_each
      buffer batch window take take_until
      filter_each retry rate_limit
      bounded_consume async_semaphore async_acquire async_semaphore::permit deliver_on_preserving)
    string(FIND "${facilities}" "\"${name}\"" index)
    if(index EQUAL -1)
      message(FATAL_ERROR "Missing installed facility: ${name}")
    endif()
  endforeach()

  function(check_contract variant diagnostic)
    try_compile(accepted
      SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/rejection.cpp"
      COMPILE_DEFINITIONS "-D${variant}"
      LINK_LIBRARIES flow::execution flow::extensions
      CXX_STANDARD ${execution_test_standard} CXX_STANDARD_REQUIRED ON
      CXX_EXTENSIONS OFF NO_CACHE OUTPUT_VARIABLE report)
    if(diagnostic STREQUAL "")
      if(NOT accepted)
        message(FATAL_ERROR "Contract control failed\n${report}")
      endif()
    elseif(accepted OR NOT report MATCHES "rejection[.]cpp[^\n]*[Ee]rror"
        OR NOT report MATCHES "${diagnostic}"
        OR report MATCHES "internal compiler error|PLEASE submit a bug report|Stack dump")
      message(FATAL_ERROR "Missing diagnostic for ${variant}\n${report}")
    endif()
    message(STATUS "Verified contract ${variant}")
  endfunction()

  check_contract(CONTROL "")
  check_contract(FALSE_PLACEMENT "get_completion_scheduler")
  check_contract(INCOMPATIBLE_RECEIVER "connect")
  check_contract(INVALID_SIGNATURE "completion_signatures_of_t")
  check_contract(INVALID_SELECTED "transform_sender")
  check_contract(RETURN_MISMATCH "completion_signatures_of_t")
endif()

function(check_literal variant diagnostic)
  set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
  try_compile(accepted
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/await-literal.cpp"
    COMPILE_DEFINITIONS "-DCASE=${variant}"
    CXX_STANDARD ${execution_test_standard} CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF NO_CACHE OUTPUT_VARIABLE report)
  if(diagnostic STREQUAL "")
    if(NOT accepted)
      message(FATAL_ERROR "Coroutine control ${variant} failed\n${report}")
    endif()
  elseif(accepted OR NOT report MATCHES "await-literal[.]cpp[^\n]*[Ee]rror"
      OR NOT report MATCHES "await_transform" OR NOT report MATCHES "${diagnostic}"
      OR report MATCHES "internal compiler error|PLEASE submit|Stack dump|fatal error:")
    message(FATAL_ERROR "Unexpected co_await diagnostic for ${variant}\n${report}")
  endif()
endfunction()

check_literal(0 "")
check_literal(1 "")
check_literal(2 "[Dd]eleted")
check_literal(3 "[Pp]rivate|inaccessible")
check_literal(4 "convert|conversion|cannot initialize")
check_literal(5 "constraint|no matching|no viable")

foreach(case IN ITEMS select-routing probe-pair vector-dispatch completion-positive retarget branch-values branch-routing branch-runtime cleanup-routing exceptional-lifetime erased-failure
    future-cancellation routes semaphore handoff bounded bounded-retirement bounded-environment
    await-discovery sequence-senders consumption-limits window
    parity-commit parity-bridge parity-merge parity-ranges
    flatten flatten-ack flatten-compose p0-scheduler)
  set(target "flow-contract-${case}")
  add_executable("${target}" "${case}.cpp")
  target_link_libraries("${target}" PRIVATE flow::execution flow::extensions flow::memory)
  if(case STREQUAL "erased-failure")
    target_sources("${target}" PRIVATE erased-failure-allocation.cpp)
  endif()
  if(case STREQUAL "branch-runtime" OR case STREQUAL "bounded-environment" OR case STREQUAL "probe-pair" OR case STREQUAL "vector-dispatch")
    target_link_libraries("${target}" PRIVATE flow::execution_hosted)
  endif()
  target_include_directories("${target}" SYSTEM PRIVATE "${BOOST_UT_INCLUDE_DIR}")
  set_target_properties("${target}" PROPERTIES
    CXX_STANDARD ${execution_test_standard} CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options("${target}" PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
  add_test(NAME "flow.execution.contract.${case}" COMMAND "${target}")
  set_tests_properties("flow.execution.contract.${case}" PROPERTIES
    LABELS integration TIMEOUT 60)
endforeach()

# Supply real, compilable contexts for the diagnostic fixtures.
add_library(flow-completion-controls OBJECT EXCLUDE_FROM_ALL
  undeclared-arity.cpp undeclared-type.cpp undeclared-error.cpp
  undeclared-stopped.cpp undeclared-reference.cpp undeclared-handler.cpp)
target_link_libraries(flow-completion-controls PRIVATE flow::execution)
target_compile_definitions(flow-completion-controls PRIVATE FLOW_COMPLETION_CONTROL)
set_target_properties(flow-completion-controls PROPERTIES
  CXX_STANDARD ${execution_test_standard} CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)

include(completion-tests.cmake)
flow_completion_tests("${execution_test_standard}")

include(vector-test.cmake)
flow_vector_test(flow-contract-probe-pair probe-pair)
flow_vector_test(flow-contract-vector-dispatch vector-dispatch)

# Pass an actual permit between independent translation units. A portable
# C++26 consumer also exercises a C++23 peer with the same installed profile.
add_library(flow-permit-peer OBJECT peer.cpp)
target_link_libraries(flow-permit-peer PRIVATE flow::execution flow::extensions)
set_target_properties(flow-permit-peer PROPERTIES
  CXX_STANDARD ${execution_test_standard} CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
if(FLOW_EXECUTION_PROFILE STREQUAL "portable")
  set_property(TARGET flow-permit-peer PROPERTY CXX_STANDARD 23)
endif()
target_link_libraries(flow-contract-semaphore PRIVATE flow-permit-peer)

function(flow_parity_contract group)
  set(target "flow-parity-${group}")
  add_executable("${target}" "parity-${group}.cpp")
  target_link_libraries("${target}" PRIVATE flow::execution flow::extensions flow::memory)
  set_target_properties("${target}" PROPERTIES
    CXX_STANDARD ${execution_test_standard} CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options("${target}" PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
  foreach(id IN LISTS ARGN)
    add_test(NAME "flow.parity.${id}" COMMAND "${target}" "${id}")
    set_tests_properties("flow.parity.${id}" PROPERTIES LABELS integration TIMEOUT 120)
  endforeach()
endfunction()

flow_parity_contract(protocol P0-04 P1-01 P1-02 P1-03)
flow_parity_contract(admission P0-05 P0-06 P2-08)
flow_parity_contract(selection P1-04 P1-05 P1-06 P1-07 P1-08 P1-09 P1-13)

# Run the same resource fixtures against the imported targets. Each binary
# exercises a different contract, including the original compile-time guards.
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  function(flow_parity_fixture id source)
    set(target "flow-parity-${id}")
    add_executable("${target}" "../${source}.cpp")
    target_link_libraries("${target}" PRIVATE flow::execution ${ARGN})
    target_include_directories("${target}" SYSTEM PRIVATE "${BOOST_UT_INCLUDE_DIR}")
    set_target_properties("${target}" PROPERTIES
      CXX_STANDARD ${execution_test_standard} CXX_STANDARD_REQUIRED ON
      CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
    add_test(NAME "flow.parity.${id}" COMMAND "${target}")
    set_tests_properties("flow.parity.${id}" PROPERTIES LABELS integration TIMEOUT 120)
  endfunction()

  flow_parity_fixture(EX-028 task-scheduler-allocator)
  flow_parity_fixture(EX-050 consumer/domain-transform)
  flow_parity_fixture(EX-097 scope)
  flow_parity_fixture(EX-098 parallel)
  flow_parity_fixture(EX-101 consumer/hosted-pool flow::execution_hosted)
  flow_parity_contract(tasks EX-089 EX-093 EX-094)
  target_sources(flow-parity-tasks PRIVATE ../coroutine.cpp ../coroutine-observer.cpp ../coroutine-unwind.cpp)
  flow_parity_contract(execution P0-07 EX-036 EX-037 EX-039 EX-047 EX-048 EX-052 EX-053
    EX-069 EX-070 EX-071 EX-075 EX-076 EX-081 EX-082 EX-083 EX-085 EX-088)
endif()

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  flow_parity_contract(await P0-01 P0-02)
  flow_parity_fixture(P0-03 domain-expressions/tests/public-calls35)
  if(TARGET flow::execution_runtime)
    flow_parity_fixture(EX-102 ../../examples/managed flow::execution_runtime)
  endif()
endif()
flow_parity_contract(erasure P1-10)
# GCC can emit a speculative call to oneTBB's cache_aligned_resource
# for a polymorphic_allocator when libstdc++ uses the TBB PSTL backend.
# Only this consumer exercises that memory resource at optimization.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  find_package(TBB CONFIG QUIET COMPONENTS tbb)
  if(TARGET TBB::tbb)
    target_link_libraries(flow-parity-erasure PRIVATE TBB::tbb)
  endif()
endif()

flow_parity_contract(fanin P1-11 P2-03 P2-04)
flow_parity_contract(consume P1-12)
flow_parity_contract(windows P2-05 P2-06 P2-07)
flow_parity_contract(reduce P2-01 P2-02)
flow_parity_contract(time P2-09 P2-10)

# Keep the independent language oracles in the installed consumer.
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  function(flow_oracle name source)
    set(target "flow-oracle-${name}")
    add_executable("${target}" "${source}")
    target_link_libraries("${target}" PRIVATE flow::execution)
    target_include_directories("${target}" SYSTEM PRIVATE "${BOOST_UT_INCLUDE_DIR}")
    set_target_properties("${target}" PROPERTIES
      CXX_STANDARD ${execution_test_standard} CXX_STANDARD_REQUIRED ON
      CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
    add_test(NAME "flow.oracle.${name}" COMMAND "${target}")
    set_tests_properties("flow.oracle.${name}" PROPERTIES LABELS integration TIMEOUT 120)
  endfunction()
  flow_oracle(discovery p0-discovery.cpp)
  foreach(length IN ITEMS 31 32 33 34 35 36 63 64 65 66 67 127 128 129 130 131)
    math(EXPR calls "${length} - 1")
    string(REPEAT "start_domain().transform_sender(ex::start_t(), " ${calls} prefix)
    string(REPEAT ", e)" ${calls} suffix)
    set(generated "${CMAKE_CURRENT_BINARY_DIR}/domain-${length}.cpp")
    configure_file(p0-domain.cpp.in "${generated}" @ONLY)
    flow_oracle("domain-${length}" "${generated}")
  endforeach()
endif()
