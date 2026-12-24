add_library(flow-graph STATIC)
add_library(flow::graph ALIAS flow-graph)
set_target_properties(flow-graph PROPERTIES
  EXPORT_NAME graph
  CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON
  POSITION_INDEPENDENT_CODE ON
)
target_link_libraries(flow-graph PUBLIC flow::memory)
target_compile_features(flow-graph PUBLIC cxx_std_23)
target_compile_options(flow-graph PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic;-fno-exceptions>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4;/EHs-;/EHc->"
)
target_sources(flow-graph
  PRIVATE frontier.cpp
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS "${PROJECT_SOURCE_DIR}/include"
    FILES "${PROJECT_SOURCE_DIR}/include/flow/graph.hpp"
)
