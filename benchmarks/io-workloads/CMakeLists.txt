cmake_minimum_required(VERSION 4.4)
project(FlowIoWorkloads LANGUAGES CXX)

find_package(flow CONFIG REQUIRED COMPONENTS runtime linux_uring)
find_package(Threads REQUIRED)

add_executable(flow-io-workloads main.cpp file.cpp tcp.cpp)
target_link_libraries(flow-io-workloads PRIVATE
  flow::runtime flow::linux_uring Threads::Threads)
target_compile_features(flow-io-workloads PRIVATE cxx_std_23)
set_target_properties(flow-io-workloads PROPERTIES
  CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON
)
target_compile_options(flow-io-workloads PRIVATE -Wall -Wextra -Wpedantic)

add_executable(flow-storage-reference storage.cpp)
target_link_libraries(flow-storage-reference PRIVATE
  PkgConfig::FlowLiburing)
target_compile_features(flow-storage-reference PRIVATE cxx_std_23)
set_target_properties(flow-storage-reference PROPERTIES
  CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON
)
target_compile_options(flow-storage-reference PRIVATE
  -Wall -Wextra -Wpedantic)

include(../adapter-identity.cmake)
sched_flow_bench_identity(flow-io-workloads)
