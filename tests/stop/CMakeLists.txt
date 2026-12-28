add_executable(flow-stop-test stop.cpp)
target_link_libraries(flow-stop-test PRIVATE flow::core)
# The core is header-only. Keep the instrumented definition local to this
# executable and consistent across all its translation units.
target_compile_definitions(flow-stop-test PRIVATE FLOW_TEST_STOP_WAIT)
set(
  FLOW_UT_INCLUDE ""
  CACHE
  PATH "Directory containing the pinned boost/ut.hpp"
)
find_path(flow_stop_ut_include boost/ut.hpp HINTS "${FLOW_UT_INCLUDE}" REQUIRED)
target_include_directories(
  flow-stop-test
  SYSTEM
  PRIVATE "${flow_stop_ut_include}"
)
set_target_properties(
  flow-stop-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-stop-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)

add_test(NAME flow.stop COMMAND flow-stop-test)
set_tests_properties(flow.stop PROPERTIES LABELS unit TIMEOUT 20)

foreach(mode IN ITEMS 23 26)
  if(mode EQUAL 26 AND NOT "cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
    continue()
  endif()
  set(target "flow-stop-constant-queries-${mode}")
  add_executable("${target}" constant-queries.cpp)
  target_link_libraries("${target}" PRIVATE flow::core)
  set_target_properties(
    "${target}"
    PROPERTIES
    CXX_STANDARD ${mode}
    CXX_STANDARD_REQUIRED
    ON
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    "${target}"
    PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
  )
  add_test(NAME "flow.stop.constant-queries-${mode}" COMMAND "${target}")
  set_tests_properties(
    "flow.stop.constant-queries-${mode}"
    PROPERTIES
    LABELS unit
    TIMEOUT
    10
  )
endforeach()
