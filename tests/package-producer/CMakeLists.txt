cmake_minimum_required(VERSION 4.4)
project(FlowPackageProbe LANGUAGES CXX)

# Flow as a subproject omits top-level examples and packaging tools.
# Only this driver registers a test. Flow itself needs no test dependencies.
if(NOT DEFINED BUILD_TESTING OR BUILD_TESTING OR
   NOT DEFINED FLOW_ENABLE_BULK OR FLOW_ENABLE_BULK OR
   NOT CMAKE_BUILD_TYPE STREQUAL "" OR
   NOT CMAKE_INSTALL_LIBDIR STREQUAL "nonstandard/libs" OR
   NOT IS_ABSOLUTE "${evidence_runner}" OR NOT EXISTS "${evidence_runner}")
  message(FATAL_ERROR "Invalid custom package probe configuration")
endif()
add_subdirectory(../.. flow)

enable_testing()
include(../CoreConsumer.cmake)
add_flow_core_consumer("${evidence_runner}")
