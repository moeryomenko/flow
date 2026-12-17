# Preserve the C++23 native regression executables in resource-only builds.
if(TARGET sched_flow::execution)
  set(example_dir "${CMAKE_CURRENT_SOURCE_DIR}")
  set(example_api sched_flow::execution)
  set(example_hosted sched_flow::execution_hosted)
  set(example_runtime sched_flow::execution_runtime)
else()
  set(example_dir "${PROJECT_SOURCE_DIR}/tests/native-examples")
  set(example_api sched_flow::core sched_flow::hosted)
  set(example_hosted sched_flow::core)
  set(example_runtime sched_flow::runtime)
endif()

add_executable(sched-flow-hosted-example "${example_dir}/hosted.cpp")
target_link_libraries(sched-flow-hosted-example PRIVATE ${example_hosted})
set_target_properties(sched-flow-hosted-example PROPERTIES
  CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON
)
target_compile_options(sched-flow-hosted-example PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)

foreach(example IN ITEMS pipe scheduling managed)
  if(example STREQUAL "managed" AND NOT TARGET ${example_runtime})
    continue()
  endif()
  set(target "sched-flow-${example}-example")
  add_executable("${target}" "${example_dir}/${example}.cpp")
  set_target_properties("${target}" PROPERTIES CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
  if(example STREQUAL "managed")
    target_link_libraries("${target}" PRIVATE ${example_runtime})
  else()
    target_link_libraries("${target}" PRIVATE ${example_api})
  endif()
  if(BUILD_TESTING)
    add_test(NAME "${target}" COMMAND "${target}")
    set_tests_properties("${target}" PROPERTIES LABELS integration TIMEOUT 20)
    if(example STREQUAL "managed")
      set_tests_properties("${target}" PROPERTIES SKIP_RETURN_CODE 77)
    endif()
  endif()
endforeach()

if(TARGET sched_flow::execution)
  add_executable(sched-flow-execution-example execution.cpp)
  target_link_libraries(sched-flow-execution-example PRIVATE sched_flow::execution)
  set_target_properties(sched-flow-execution-example PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
  if(BUILD_TESTING)
    add_test(NAME sched-flow-execution-example COMMAND sched-flow-execution-example)
    set_tests_properties(sched-flow-execution-example PROPERTIES LABELS integration TIMEOUT 10)
  endif()
endif()

# An explicitly selected C++26 profile must not raise consumer language levels.
if(TARGET sched_flow::execution AND NOT SCHED_FLOW_EXECUTION_PROFILE STREQUAL "portable")
  foreach(execution_example IN ITEMS hosted pipe scheduling managed execution)
    if(TARGET sched-flow-${execution_example}-example)
      set_target_properties(sched-flow-${execution_example}-example PROPERTIES
        CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON)
    endif()
  endforeach()
endif()
