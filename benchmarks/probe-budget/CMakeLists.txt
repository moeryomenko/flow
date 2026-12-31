cmake_minimum_required(VERSION 4.4)
project(flow_p2_probe LANGUAGES CXX)
if(NOT DEFINED FLOW_PREFIX)
  message(FATAL_ERROR "Pass -DFLOW_PREFIX=/absolute/install/prefix")
endif()
find_package(flow CONFIG REQUIRED COMPONENTS runtime
             PATHS "${FLOW_PREFIX}" NO_DEFAULT_PATH)
find_package(Threads REQUIRED)
add_executable(flow-p2-probe probe.cpp)
target_link_libraries(flow-p2-probe PRIVATE flow::runtime Threads::Threads)
target_compile_features(flow-p2-probe PRIVATE cxx_std_23)
set_target_properties(flow-p2-probe PROPERTIES
  CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON INTERPROCEDURAL_OPTIMIZATION OFF)
target_compile_options(flow-p2-probe PRIVATE -Wall -Wextra -Wpedantic
  -march=x86-64 -mno-avx -mno-avx2 -fno-lto)
