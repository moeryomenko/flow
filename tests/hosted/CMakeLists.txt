find_path(
  flow_hosted_ut_include boost/ut.hpp
  HINTS "${FLOW_UT_INCLUDE}"
  REQUIRED
)

add_executable(flow-hosted-test hosted.cpp hosted-ut.cpp)
target_link_libraries(flow-hosted-test PRIVATE flow::core)
target_include_directories(
  flow-hosted-test
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../consumer"
)
target_include_directories(
  flow-hosted-test
  SYSTEM
  PRIVATE "${flow_hosted_ut_include}"
)
set_target_properties(
  flow-hosted-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-hosted-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)

add_test(NAME flow.hosted COMMAND flow-hosted-test)
set_tests_properties(flow.hosted PROPERTIES LABELS unit TIMEOUT 10)
