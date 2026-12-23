add_executable(flow-execution-test execution.cpp)
target_link_libraries(flow-execution-test PRIVATE flow::core)
set_target_properties(flow-execution-test PROPERTIES
  CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON
)
target_compile_options(flow-execution-test PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)

add_test(NAME flow.execution COMMAND flow-execution-test)
set_tests_properties(flow.execution PROPERTIES LABELS unit TIMEOUT 10)
