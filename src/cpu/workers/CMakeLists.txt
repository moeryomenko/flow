add_library(flow-hosted STATIC hosted.cpp)

add_library(flow::hosted ALIAS flow-hosted)
set_target_properties(
  flow-hosted
  PROPERTIES
  EXPORT_NAME hosted
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
  POSITION_INDEPENDENT_CODE
  ON
)
target_link_libraries(
  flow-hosted
  PUBLIC flow flow-memory
  PRIVATE $<BUILD_INTERFACE:flow-cpu-admission>
)
target_include_directories(flow-hosted PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(
  flow-hosted
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)

add_subdirectory(../kernels kernels)

add_library(flow-fabric OBJECT fabric.cpp)
set_target_properties(
  flow-fabric
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
  POSITION_INDEPENDENT_CODE
  ON
)
target_link_libraries(flow-fabric PRIVATE flow flow-memory flow-cpu-admission)
target_include_directories(flow-fabric PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(
  flow-fabric
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)

if(SCHED_FLOW_PERF_OBS_02)
  target_compile_definitions(flow-hosted PRIVATE SCHED_FLOW_PERF_OBS_02)
  target_compile_definitions(flow-fabric PRIVATE SCHED_FLOW_PERF_OBS_02)
endif()
target_sources(flow-hosted PRIVATE $<TARGET_OBJECTS:flow-fabric>)

# Keep both public names on the same worker fabric and kernel registry.
add_library(flow-cpu INTERFACE)

add_library(flow::cpu ALIAS flow-cpu)
set_target_properties(flow-cpu PROPERTIES EXPORT_NAME cpu)
target_link_libraries(flow-cpu INTERFACE flow-hosted)
