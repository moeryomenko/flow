add_executable(sched-flow-hosted-example hosted.cpp)
target_link_libraries(sched-flow-hosted-example PRIVATE sched_flow::core)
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
  if(example STREQUAL "managed" AND NOT TARGET sched_flow::runtime)
    continue()
  endif()
  set(target "sched-flow-${example}-example")
  add_executable("${target}" "${example}.cpp")
  set_target_properties("${target}" PROPERTIES CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
  if(example STREQUAL "managed")
    target_link_libraries("${target}" PRIVATE sched_flow::runtime)
  else()
    target_link_libraries("${target}" PRIVATE sched_flow::core sched_flow::hosted)
  endif()
  if(BUILD_TESTING)
    add_test(NAME "${target}" COMMAND "${target}")
    set_tests_properties("${target}" PROPERTIES LABELS integration TIMEOUT 20)
    if(example STREQUAL "managed")
      set_tests_properties("${target}" PROPERTIES SKIP_RETURN_CODE 77)
    endif()
  endif()
endforeach()

if(TARGET sched_flow::execution26)
  add_executable(sched-flow-execution26-example execution26.cpp)
  target_link_libraries(sched-flow-execution26-example PRIVATE sched_flow::execution26)
  set_target_properties(sched-flow-execution26-example PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
  if(BUILD_TESTING)
    add_test(NAME sched-flow-execution26-example COMMAND sched-flow-execution26-example)
    set_tests_properties(sched-flow-execution26-example PROPERTIES LABELS integration TIMEOUT 10)
  endif()
endif()
