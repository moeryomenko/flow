cmake_minimum_required(VERSION 4.4)
project(FlowScan LANGUAGES CXX)

find_package(flow CONFIG REQUIRED COMPONENTS runtime)

add_executable(flow-scan scan.cpp)
target_link_libraries(flow-scan PRIVATE flow::runtime)
target_compile_features(flow-scan PRIVATE cxx_std_23)
set_target_properties(flow-scan PROPERTIES
  CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON
)
target_compile_options(flow-scan PRIVATE -Wall -Wextra -Wpedantic)

include(../adapter-identity.cmake)
sched_flow_bench_identity(flow-scan)
