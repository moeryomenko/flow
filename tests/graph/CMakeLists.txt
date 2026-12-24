set(
  FLOW_UT_INCLUDE ""
  CACHE
  PATH "Directory containing the pinned boost/ut.hpp"
)
find_path(
  flow_frontier_ut_include boost/ut.hpp
  HINTS "${FLOW_UT_INCLUDE}"
  REQUIRED
)

add_executable(flow-frontier-test frontier.cpp)
target_include_directories(
  flow-frontier-test
  SYSTEM
  PRIVATE "${flow_frontier_ut_include}"
)
target_link_libraries(flow-frontier-test PRIVATE flow::graph)
set_target_properties(
  flow-frontier-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-frontier-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)
add_test(NAME flow.frontier COMMAND flow-frontier-test)
set_tests_properties(
  flow.frontier
  PROPERTIES
  LABELS "unit;integration"
  TIMEOUT
  20
)

get_property(consumer_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
add_test(
  NAME flow.graph-installed-consumer
  COMMAND
  "${CMAKE_COMMAND}"
  -Devidence_suite=graph
  "-Devidence_runner=$<TARGET_FILE:flow-ctest-evidence>"
  "-Dproducer_build=${PROJECT_BINARY_DIR}"
  "-Dproducer_libdir=${CMAKE_INSTALL_LIBDIR}"
  "-Dconsumer_source=${CMAKE_CURRENT_SOURCE_DIR}/consumer"
  "-Dtest_root=${CMAKE_CURRENT_BINARY_DIR}"
  "-Dgenerator=${CMAKE_GENERATOR}"
  "-Dgenerator_platform=${CMAKE_GENERATOR_PLATFORM}"
  "-Dgenerator_toolset=${CMAKE_GENERATOR_TOOLSET}"
  "-Dmulti_config=${consumer_multi_config}"
  "-Dcompiler=${CMAKE_CXX_COMPILER}"
  "-Dconfig=$<CONFIG>"
  "-Dctest=${CMAKE_CTEST_COMMAND}"
  -P
  "${CMAKE_CURRENT_SOURCE_DIR}/../installed-consumer.cmake"
)
set_tests_properties(
  flow.graph-installed-consumer
  PROPERTIES
  LABELS consumer
  TIMEOUT
  180
)
