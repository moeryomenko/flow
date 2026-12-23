add_library(flow-extensions INTERFACE)
add_library(flow::extensions ALIAS flow-extensions)
set_target_properties(flow-extensions PROPERTIES EXPORT_NAME extensions)
target_link_libraries(flow-extensions INTERFACE flow::core)
target_sources(flow-extensions
  INTERFACE
    FILE_SET HEADERS
    BASE_DIRS "${PROJECT_SOURCE_DIR}/include"
    FILES
      "${PROJECT_SOURCE_DIR}/include/flow/ext/queue.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/ext/cleanup.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/ext/scope.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/detail/scope-spawn.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/ext/time.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/ext/handoff.hpp"
)
if(SCHED_FLOW_ENABLE_BULK)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
     AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU"
     AND SCHED_FLOW_STANDARD_LIBRARY STREQUAL "libc++")
    target_compile_options(flow-extensions INTERFACE
      "$<$<COMPILE_LANGUAGE:CXX>:-fexperimental-library>")
    target_link_options(flow-extensions INTERFACE
      "$<$<LINK_LANGUAGE:CXX>:-fexperimental-library>")
  endif()
  target_sources(flow-extensions INTERFACE
    FILE_SET HEADERS
    FILES "${PROJECT_SOURCE_DIR}/include/flow/ext/bulk.hpp"
  )
endif()
