add_library(flow-runtime STATIC
  runtime.cpp file_transform.cpp managed_flow.cpp provider.cpp metrics/hardware.cpp
  metrics/metrics.cpp policy/prefetch.cpp)
add_library(flow::runtime ALIAS flow-runtime)
set_target_properties(flow-runtime PROPERTIES
  EXPORT_NAME runtime
  CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON
  POSITION_INDEPENDENT_CODE ON
)
target_compile_options(flow-runtime PRIVATE
  -Wall -Wextra -Wpedantic -fno-exceptions)
target_include_directories(flow-runtime PRIVATE
  . ../cpu/admission ../cpu/workers ../cpu/kernels ../io/uring ../io/files
)
target_link_libraries(flow-runtime
  PUBLIC flow::hosted flow::linux_uring flow::graph
         flow::extensions
  PRIVATE PkgConfig::FlowLiburing
          "$<BUILD_LOCAL_INTERFACE:flow-operation-control>"
)
target_sources(flow-runtime
  PRIVATE development_smt.hpp managed_lifecycle_probe.hpp scheduled-io-queue.hpp state.hpp
    metrics/metrics.hpp policy/prefetch.hpp
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS "${PROJECT_SOURCE_DIR}/include"
    FILES "${PROJECT_SOURCE_DIR}/include/flow/runtime.hpp"
          "${PROJECT_SOURCE_DIR}/include/flow/runtime-provider.hpp"
          "${PROJECT_SOURCE_DIR}/include/flow/provider.h"
          "${PROJECT_SOURCE_DIR}/include/flow/detail/observation.hpp"
)
