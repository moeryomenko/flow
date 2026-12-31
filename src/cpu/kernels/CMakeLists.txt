target_sources(flow-hosted
  PRIVATE kernels.cpp platform.cpp
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS "${PROJECT_SOURCE_DIR}/include"
    FILES "${PROJECT_SOURCE_DIR}/include/flow/cpu.hpp"
          "${PROJECT_SOURCE_DIR}/include/flow/cpu/primitives.hpp"
          "${PROJECT_SOURCE_DIR}/include/flow/cpu/probe-selector.hpp"
          "${PROJECT_SOURCE_DIR}/include/flow/cpu/adaptive.hpp"
)
target_include_directories(flow-hosted PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
   CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$" AND
   CMAKE_SIZEOF_VOID_P EQUAL 8 AND
   CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$" AND
   CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
  target_compile_definitions(flow-hosted PRIVATE FLOW_NATIVE_VECTOR=1)
  target_compile_options(flow-hosted PRIVATE
    -march=x86-64 -mno-avx -mno-avx2 -mno-fma -mno-avx512f -fno-lto)
  set_target_properties(flow-hosted PROPERTIES
    INTERPROCEDURAL_OPTIMIZATION OFF)

  function(add_flow_isa name source)
    set(target "flow-kernel-${name}")
    add_library("${target}" OBJECT "${source}")
    set_target_properties("${target}" PROPERTIES
      CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON
      POSITION_INDEPENDENT_CODE ON INTERPROCEDURAL_OPTIMIZATION OFF)
    target_link_libraries("${target}" PRIVATE
      flow flow-memory flow-cpu-admission)
    target_include_directories("${target}" PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/../workers")
    target_compile_options("${target}" PRIVATE
      -Wall -Wextra -Wpedantic -march=x86-64 -fno-lto -fno-fast-math
      -ffp-contract=off -frounding-math ${ARGN})
    target_sources(flow-hosted PRIVATE $<TARGET_OBJECTS:${target}>)
  endfunction()

  add_flow_isa(avx2 avx2.cpp -mavx2 -mno-fma -mno-avx512f)
  add_flow_isa(reduce-avx2 reduce-avx2.cpp -mavx2 -mno-fma -mno-avx512f)
  add_flow_isa(refill-avx2 refill-avx2.cpp -mavx2 -mno-fma -mno-avx512f)
  add_flow_isa(fma fma.cpp -mavx2 -mfma -mno-avx512f)
  add_flow_isa(avx512 avx512.cpp -mno-fma -mavx512f)
else()
  target_compile_definitions(flow-hosted PRIVATE FLOW_NATIVE_VECTOR=0)
endif()
