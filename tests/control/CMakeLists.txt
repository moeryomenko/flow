find_package(Threads REQUIRED)
set(
  FLOW_UT_INCLUDE ""
  CACHE
  PATH "Directory containing the pinned boost/ut.hpp"
)
find_path(
  flow_control_ut_include boost/ut.hpp
  HINTS "${FLOW_UT_INCLUDE}"
  REQUIRED
)

add_executable(flow-operation-control-test operation_control.cpp)
target_include_directories(
  flow-operation-control-test
  SYSTEM
  PRIVATE "${flow_control_ut_include}"
)
target_link_libraries(
  flow-operation-control-test
  PRIVATE flow-operation-control Threads::Threads
)
set_target_properties(
  flow-operation-control-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-operation-control-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)

add_test(
  NAME flow.control.interleavings
  COMMAND flow-operation-control-test interleavings
)
add_test(NAME flow.control.races COMMAND flow-operation-control-test races)
set_tests_properties(
  flow.control.interleavings flow.control.races
  PROPERTIES
  LABELS unit
  TIMEOUT
  20
)

add_executable(flow-callback-retirement-test callback_retirement.cpp)
target_compile_definitions(
  flow-callback-retirement-test
  PRIVATE FLOW_TEST_RETIREMENT_ACK
)
target_include_directories(
  flow-callback-retirement-test
  SYSTEM
  PRIVATE "${flow_control_ut_include}"
)
target_link_libraries(
  flow-callback-retirement-test
  PRIVATE flow-operation-control
)
set_target_properties(
  flow-callback-retirement-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-callback-retirement-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)
add_test(
  NAME flow.control.callback-retirement
  COMMAND flow-callback-retirement-test
)
set_tests_properties(
  flow.control.callback-retirement
  PROPERTIES
  LABELS unit
  TIMEOUT
  20
)
