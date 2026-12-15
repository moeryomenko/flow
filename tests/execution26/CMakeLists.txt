foreach(case IN ITEMS protocol domains algorithms inline-cost transitions fan-in bulk scope coroutine
    parallel parallel-replacement)
  set(target "sched-flow-execution26-${case}")
  add_executable("${target}" "${case}.cpp")
  target_link_libraries("${target}" PRIVATE sched_flow::execution26)
  set_target_properties("${target}" PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options("${target}" PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
  add_test(NAME "sched-flow.execution26.${case}" COMMAND "${target}")
  set_tests_properties("sched-flow.execution26.${case}" PROPERTIES LABELS unit TIMEOUT 15)
endforeach()

target_compile_definitions(sched-flow-execution26-protocol PRIVATE
  SCHED_FLOW_CHECK_CONSTEXPR)
target_compile_definitions(sched-flow-execution26-coroutine PRIVATE
  SCHED_FLOW_CHECK_CONSTEXPR)

add_test(NAME sched-flow.execution26.scope.unjoined
  COMMAND sched-flow-execution26-scope unjoined)
set_tests_properties(sched-flow.execution26.scope.unjoined PROPERTIES LABELS unit TIMEOUT 10)
add_test(NAME sched-flow.execution26.parallel-replacement.missing
  COMMAND sched-flow-execution26-parallel-replacement missing)
set_tests_properties(sched-flow.execution26.parallel-replacement.missing PROPERTIES LABELS unit TIMEOUT 10)

add_executable(sched-flow-execution26-hosted-test hosted.cpp)
target_link_libraries(sched-flow-execution26-hosted-test PRIVATE sched_flow::execution26_hosted)
set_target_properties(sched-flow-execution26-hosted-test PROPERTIES
  CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
target_compile_options(sched-flow-execution26-hosted-test PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
add_test(NAME sched-flow.execution26.hosted COMMAND sched-flow-execution26-hosted-test)
set_tests_properties(sched-flow.execution26.hosted PROPERTIES LABELS integration TIMEOUT 20)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
  add_library(sched-flow-execution26-cpu-gate OBJECT cpu-gate.cpp)
  target_link_libraries(sched-flow-execution26-cpu-gate PRIVATE
    sched_flow::core sched-flow-operation-control)
  target_include_directories(sched-flow-execution26-cpu-gate PRIVATE
    "${PROJECT_SOURCE_DIR}/src/cpu/workers" "${PROJECT_SOURCE_DIR}/src/cpu/admission")
  set_target_properties(sched-flow-execution26-cpu-gate PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options(sched-flow-execution26-cpu-gate PRIVATE -Wall -Wextra -Wpedantic)
  set(wrap_cpu_publication "LINKER:--wrap=_ZN10sched_flow3cpu7workers6fabric7publishERKNS1_4workEb")
  target_link_options(sched-flow-execution26-hosted-test PRIVATE "${wrap_cpu_publication}")
  target_link_libraries(sched-flow-execution26-hosted-test PRIVATE sched-flow-execution26-cpu-gate)
  target_compile_definitions(sched-flow-execution26-hosted-test PRIVATE TEST_NATIVE_CPU_GATE)
endif()

if(TARGET sched_flow::execution26_runtime)
  add_executable(sched-flow-execution26-runtime-test runtime.cpp)
  target_link_libraries(sched-flow-execution26-runtime-test PRIVATE sched_flow::execution26_runtime)
  set_target_properties(sched-flow-execution26-runtime-test PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options(sched-flow-execution26-runtime-test PRIVATE -Wall -Wextra -Wpedantic)
  target_link_options(sched-flow-execution26-runtime-test PRIVATE
    "LINKER:--wrap=_ZN10sched_flow14runtime_detail5state7wake_ioEv"
    "LINKER:--wrap=_ZN10sched_flow15runtime_control6submitERKNS_14runtime_detail7io_workE"
    "${wrap_cpu_publication}")
  target_sources(sched-flow-execution26-runtime-test PRIVATE io-gate.cpp)
  target_link_libraries(sched-flow-execution26-runtime-test PRIVATE
    sched-flow-execution26-cpu-gate sched-flow-operation-control PkgConfig::SchedFlowLiburing)
  target_include_directories(sched-flow-execution26-runtime-test PRIVATE
    "${PROJECT_SOURCE_DIR}/src/runtime" "${PROJECT_SOURCE_DIR}/src/cpu/admission"
    "${PROJECT_SOURCE_DIR}/src/cpu/workers" "${PROJECT_SOURCE_DIR}/src/cpu/kernels"
    "${PROJECT_SOURCE_DIR}/src/io/uring" "${PROJECT_SOURCE_DIR}/src/io/files")
  add_test(NAME sched-flow.execution26.runtime COMMAND sched-flow-execution26-runtime-test)
  set_tests_properties(sched-flow.execution26.runtime PROPERTIES LABELS "integration;native" TIMEOUT 25)
endif()

get_property(consumer_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
add_test(NAME sched-flow.execution26.installed-consumer
  COMMAND "${CMAKE_COMMAND}"
    "-Dproducer_build=${PROJECT_BINARY_DIR}"
    "-Dproducer_libdir=${CMAKE_INSTALL_LIBDIR}"
    "-Dconsumer_source=${CMAKE_CURRENT_SOURCE_DIR}/consumer"
    "-Dexecution26_example_source=${PROJECT_SOURCE_DIR}/examples/execution26.cpp"
    "-Dtest_root=${CMAKE_CURRENT_BINARY_DIR}"
    "-Dgenerator=${CMAKE_GENERATOR}"
    "-Dgenerator_platform=${CMAKE_GENERATOR_PLATFORM}"
    "-Dgenerator_toolset=${CMAKE_GENERATOR_TOOLSET}"
    "-Dmulti_config=${consumer_multi_config}"
    "-Dcompiler=${CMAKE_CXX_COMPILER}"
    "-Dconfig=$<CONFIG>"
    "-Dctest=${CMAKE_CTEST_COMMAND}"
    -P "${PROJECT_SOURCE_DIR}/tests/installed-consumer.cmake")
set_tests_properties(sched-flow.execution26.installed-consumer PROPERTIES
  LABELS consumer TIMEOUT 90)
