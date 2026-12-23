cmake_minimum_required(VERSION 4.4)
project(FlowPressureWorkloads LANGUAGES CXX)

find_package(flow CONFIG REQUIRED COMPONENTS runtime)

add_executable(flow-pressure main.cpp cancel.cpp memory.cpp shutdown.cpp)
target_link_libraries(flow-pressure PRIVATE flow::runtime)
target_compile_features(flow-pressure PRIVATE cxx_std_23)
set_target_properties(flow-pressure PROPERTIES
  CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON
)
target_compile_options(flow-pressure PRIVATE -Wall -Wextra -Wpedantic)

include(../adapter-identity.cmake)
sched_flow_bench_identity(flow-pressure)
