cmake_minimum_required(VERSION 4.4)
project(FlowRoutingConsumer LANGUAGES CXX)
enable_testing()
if(NOT CMAKE_CXX_STANDARD MATCHES "^(23|26)$")
  message(FATAL_ERROR "Set CMAKE_CXX_STANDARD to 23 or 26")
endif()
find_package(Threads REQUIRED)
find_package(flow CONFIG REQUIRED COMPONENTS execution
  PATHS "${CMAKE_PREFIX_PATH}" NO_DEFAULT_PATH)
find_path(BOOST_UT_INCLUDE_DIR boost/ut.hpp PATHS "${FLOW_UT_INCLUDE}"
  NO_DEFAULT_PATH REQUIRED)
file(READ "${flow_FEATURE_MANIFEST}" manifest)
string(JSON profile GET "${manifest}" execution language_profile)
string(JSON facilities GET "${manifest}" execution facilities)
string(FIND "${facilities}" "\"signature_scheduler_t\"" found)
if(NOT profile STREQUAL "portable" OR found EQUAL -1)
  message(FATAL_ERROR "Expected portable Flow with signature_scheduler_t")
endif()

foreach(case IN ITEMS transfer-routing signature-routing provenance
                      dynamic-routing packing-discovery effect-routing
                      site-routing arrival-routing launch-sharing bulk-input
                      public-routing nested-launch
                      route-domains shared-fallback)
  add_executable("${case}" "../contracts/${case}.cpp")
  target_link_libraries("${case}" PRIVATE flow::execution Threads::Threads)
  target_include_directories("${case}" SYSTEM PRIVATE "${BOOST_UT_INCLUDE_DIR}")
  set_target_properties("${case}" PROPERTIES
    CXX_STANDARD "${CMAKE_CXX_STANDARD}" CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options("${case}" PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME "flow.execution.contract.${case}" COMMAND "${case}")
  set_tests_properties("flow.execution.contract.${case}" PROPERTIES TIMEOUT 60)
endforeach()
