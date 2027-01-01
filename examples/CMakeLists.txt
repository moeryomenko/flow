# Preserve the C++23 native regression executables in resource-only builds.
if(TARGET flow::execution)
  set(example_dir "${CMAKE_CURRENT_SOURCE_DIR}")
  set(example_api flow::execution)
  set(example_hosted flow::execution_hosted)
  set(example_runtime flow::execution_runtime)
else()
  set(example_dir "${PROJECT_SOURCE_DIR}/tests/native-examples")
  set(example_api flow::core flow::hosted)
  set(example_hosted flow::core)
  set(example_runtime flow::runtime)
endif()

add_executable(flow-hosted-example "${example_dir}/hosted.cpp")
target_link_libraries(flow-hosted-example PRIVATE ${example_hosted})
set_target_properties(flow-hosted-example PROPERTIES
  CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON
)
target_compile_options(flow-hosted-example PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)

foreach(example IN ITEMS pipe scheduling managed)
  if(example STREQUAL "managed" AND NOT TARGET ${example_runtime})
    continue()
  endif()
  set(target "flow-${example}-example")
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

if(TARGET flow::execution)
  include(flow_pipeline.cmake)
  add_library(flow-vector-dispatch-example OBJECT vector-dispatch.cpp)
  target_link_libraries(flow-vector-dispatch-example PRIVATE flow::execution_hosted)
  set_target_properties(flow-vector-dispatch-example PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
  add_executable(flow-execution-example execution.cpp)
  target_link_libraries(flow-execution-example PRIVATE flow::execution_hosted)
  set_target_properties(flow-execution-example PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
  if(BUILD_TESTING)
    add_test(NAME flow-execution-example COMMAND flow-execution-example)
    set_tests_properties(flow-execution-example PROPERTIES LABELS integration TIMEOUT 10)
  endif()
endif()

# An explicitly selected C++26 profile must not raise consumer language levels.
if(TARGET flow::execution AND NOT FLOW_EXECUTION_PROFILE STREQUAL "portable")
  foreach(execution_example IN ITEMS hosted pipe scheduling managed execution vector-dispatch)
    if(TARGET flow-${execution_example}-example)
      set_target_properties(flow-${execution_example}-example PROPERTIES
        CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON)
    endif()
  endforeach()
endif()
