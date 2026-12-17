add_executable(sched-flow-stop-test stop.cpp)
target_link_libraries(sched-flow-stop-test PRIVATE sched_flow::core)
set_target_properties(sched-flow-stop-test PROPERTIES
  CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON
)
target_compile_options(sched-flow-stop-test PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)

add_test(NAME sched-flow.stop COMMAND sched-flow-stop-test)
set_tests_properties(sched-flow.stop PROPERTIES LABELS unit TIMEOUT 20)

foreach(mode IN ITEMS 23 26)
  if(mode EQUAL 26 AND NOT "cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
    continue()
  endif()
  set(target "sched-flow-stop-constant-queries-${mode}")
  add_executable("${target}" constant-queries.cpp)
  target_link_libraries("${target}" PRIVATE sched_flow::core)
  set_target_properties("${target}" PROPERTIES
    CXX_STANDARD ${mode} CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options("${target}" PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
  add_test(NAME "sched-flow.stop.constant-queries-${mode}" COMMAND "${target}")
  set_tests_properties("sched-flow.stop.constant-queries-${mode}"
    PROPERTIES LABELS unit TIMEOUT 10)
endforeach()
