find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
set(FLOW_QUEUE_ROUNDS 11 CACHE STRING "Paired rounds after one warm-up (minimum 2)")
if(NOT FLOW_QUEUE_ROUNDS MATCHES "^[1-9][0-9]*$" OR FLOW_QUEUE_ROUNDS LESS 2)
  message(FATAL_ERROR "FLOW_QUEUE_ROUNDS must be an integer >= 2")
endif()

set(input "${PROJECT_SOURCE_DIR}/include/flow/ext/queue.hpp")
set(generator "${CMAKE_CURRENT_SOURCE_DIR}/variants.py")
set(out "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(variants parent wrap arm commit count-parent count-commit)
set(outputs)
foreach(v IN LISTS variants)
  list(APPEND outputs "${out}/${v}/flow/ext/queue.hpp")
endforeach()
add_custom_command(OUTPUT ${outputs}
  COMMAND Python3::Interpreter "${generator}" "${input}" "${out}"
  DEPENDS "${generator}" "${input}" VERBATIM)
add_custom_target(flow-queue-variants DEPENDS ${outputs})

set(programs)
set(paths)
set(index 0)
foreach(v IN LISTS variants)
  math(EXPR index "${index} + 1")
  set(target "flow-queue-bench-${v}")
  if(v MATCHES "^count-")
    add_executable("${target}" count.cpp)
    if(BUILD_TESTING)
      add_test(NAME "flow.queue.${v}" COMMAND "${target}")
      set_tests_properties("flow.queue.${v}" PROPERTIES
        LABELS "queue-benchmark;smoke" TIMEOUT 60)
    endif()
  else()
    add_executable("${target}" bench.cpp)
    list(APPEND paths "$<TARGET_FILE:${target}>")
  endif()
  list(APPEND programs "${target}")
  add_dependencies("${target}" flow-queue-variants)
  target_compile_definitions("${target}" PRIVATE FLOW_QUEUE_EXPECTED_ID=${index})
  target_compile_features("${target}" PRIVATE cxx_std_23)
  target_include_directories("${target}" BEFORE PRIVATE "${out}/${v}")
  target_link_libraries("${target}" PRIVATE flow::extensions)
  set_target_properties("${target}" PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options("${target}" PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
endforeach()

add_custom_target(flow-queue-benchmarks DEPENDS ${programs})
set(driver "${CMAKE_CURRENT_SOURCE_DIR}/compare.py")
if(BUILD_TESTING)
  add_test(NAME flow.queue.benchmark-smoke
    COMMAND Python3::Interpreter "${driver}" --smoke ${paths})
  set_tests_properties(flow.queue.benchmark-smoke PROPERTIES
    LABELS "queue-benchmark;smoke" TIMEOUT 90 RUN_SERIAL TRUE)
endif()
add_custom_target(flow-queue-compare
  COMMAND Python3::Interpreter "${driver}" --rounds "${FLOW_QUEUE_ROUNDS}"
    --output "${CMAKE_CURRENT_BINARY_DIR}/results/$<CONFIG>" ${paths}
  DEPENDS ${programs} "${driver}" USES_TERMINAL VERBATIM)
