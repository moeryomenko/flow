cmake_minimum_required(VERSION 4.4)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  project(FlowQueueConsumer LANGUAGES CXX)
  include(CTest)
  find_package(flow CONFIG REQUIRED COMPONENTS extensions)
endif()

find_path(flow_queue_ut_include boost/ut.hpp HINTS "${FLOW_UT_INCLUDE}" REQUIRED)

set(FLOW_QUEUE_SANITIZER "" CACHE STRING "Private queue sanitizer: address, leak, undefined or thread")
if(NOT FLOW_QUEUE_SANITIZER MATCHES "^(|address|leak|undefined|thread)$")
  message(FATAL_ERROR "Unsupported FLOW_QUEUE_SANITIZER")
endif()

function(flow_queue_instrument target)
  if(NOT FLOW_QUEUE_SANITIZER)
    return()
  endif()
  if(NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
    message(FATAL_ERROR "Queue sanitizer profiles require the GNU driver interface")
  endif()
  target_compile_options("${target}" PRIVATE
    "-fsanitize=${FLOW_QUEUE_SANITIZER}" -fno-sanitize-recover=all -fno-omit-frame-pointer -g1)
  target_link_options("${target}" PRIVATE "-fsanitize=${FLOW_QUEUE_SANITIZER}")
endfunction()

function(flow_queue_test name)
  set(target "flow-queue-${name}")
  add_executable("${target}" queue-ut.cpp)
  target_link_libraries("${target}" PRIVATE flow::extensions)
  target_include_directories("${target}" SYSTEM PRIVATE "${flow_queue_ut_include}")
  target_compile_features("${target}" PRIVATE cxx_std_23)
  set_target_properties("${target}" PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options("${target}" PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
  flow_queue_instrument("${target}")
  add_test(NAME "flow.queue.${name}" COMMAND "${target}")
  set_tests_properties("flow.queue.${name}" PROPERTIES
    LABELS "unit;queue-protocol" TIMEOUT 90 PROCESSORS 4)
endfunction()

flow_queue_test(public)
include("${CMAKE_CURRENT_SOURCE_DIR}/../consumer/queue.cmake")
set(static_source "${CMAKE_CURRENT_SOURCE_DIR}/../consumer")
flow_static_case(flow-static-queue "${static_source}" static-threaded.cpp)
flow_queue_instrument(flow-static-queue)
if(FLOW_QUEUE_SANITIZER STREQUAL "thread")
  target_compile_definitions(flow-static-queue PRIVATE FLOW_QUEUE_REQUIRE_TSAN=1)
endif()
flow_noalloc_case(flow-static-queue-noalloc "${static_source}")
set_tests_properties(flow-static-queue PROPERTIES LABELS "unit;queue-protocol;static" TIMEOUT 120)
set_tests_properties(flow-static-queue-noalloc PROPERTIES LABELS "unit;queue-protocol;noalloc")
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  set_property(TEST flow.queue.public flow-static-queue flow-static-queue-noalloc
    APPEND PROPERTY LABELS consumer)
  return()
endif()

flow_queue_instrument(flow-queue)
find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
set(input "${PROJECT_SOURCE_DIR}/include/flow/ext/queue.hpp")
set(overlay "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(output "${overlay}/flow/ext/queue.hpp")
set(generator "${CMAKE_CURRENT_SOURCE_DIR}/instrument.py")
add_custom_command(OUTPUT "${output}"
  COMMAND Python3::Interpreter "${generator}" "${input}" "${output}"
  DEPENDS "${input}" "${generator}" VERBATIM)
flow_queue_test(deterministic)
target_sources(flow-queue-deterministic PRIVATE "${output}" probes.hpp)
target_include_directories(flow-queue-deterministic BEFORE PRIVATE "${overlay}")
target_compile_definitions(flow-queue-deterministic PRIVATE FLOW_QUEUE_PROBES=1)
add_test(NAME flow.queue.model
  COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/model.py")
set_tests_properties(flow.queue.model PROPERTIES LABELS "unit;queue-protocol" TIMEOUT 30)
add_custom_target(flow-queue-tests DEPENDS flow-queue-public flow-queue-deterministic
  flow-static-queue flow-static-queue-noalloc)
