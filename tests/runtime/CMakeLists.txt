find_path(flow_runtime_ut_include boost/ut.hpp HINTS "${FLOW_UT_INCLUDE}" REQUIRED)

add_executable(flow-runtime-test contract.cpp)
target_include_directories(
  flow-runtime-test
  SYSTEM
  PRIVATE "${flow_runtime_ut_include}"
)
target_link_libraries(flow-runtime-test PRIVATE flow::runtime)
target_include_directories(
  flow-runtime-test
  PRIVATE "${PROJECT_SOURCE_DIR}/src/runtime"
)
set_target_properties(
  flow-runtime-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-runtime-test
  PRIVATE -Wall -Wextra -Wpedantic -fno-exceptions
)
add_test(NAME flow.runtime COMMAND flow-runtime-test)
set_tests_properties(flow.runtime PROPERTIES LABELS integration TIMEOUT 20)

add_executable(flow-runtime-smt-test smt.cpp)
target_include_directories(
  flow-runtime-smt-test
  SYSTEM
  PRIVATE "${flow_runtime_ut_include}"
)
target_link_libraries(
  flow-runtime-smt-test
  PRIVATE flow::runtime flow-operation-control PkgConfig::FlowLiburing
)
target_include_directories(
  flow-runtime-smt-test
  PRIVATE
  "${PROJECT_SOURCE_DIR}/src/runtime"
  "${PROJECT_SOURCE_DIR}/src/cpu/admission"
  "${PROJECT_SOURCE_DIR}/src/cpu/workers"
  "${PROJECT_SOURCE_DIR}/src/cpu/kernels"
  "${PROJECT_SOURCE_DIR}/src/io/uring"
  "${PROJECT_SOURCE_DIR}/src/io/files"
)
set_target_properties(
  flow-runtime-smt-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-runtime-smt-test
  PRIVATE -Wall -Wextra -Wpedantic -fno-exceptions
)
target_link_options(
  flow-runtime-smt-test
  PRIVATE LINKER:--wrap=pthread_create LINKER:--wrap=pthread_join
)
add_test(NAME flow.runtime-development-smt COMMAND flow-runtime-smt-test)
add_test(NAME flow.runtime-topology COMMAND flow-runtime-smt-test production)
add_test(
  NAME flow.runtime-distinct-cores
  COMMAND flow-runtime-smt-test distinct
)
add_test(
  NAME flow.runtime-owner-results
  COMMAND flow-runtime-smt-test owner-results
)
foreach(mode IN ITEMS observe fixed protected)
  add_test(
    NAME flow.runtime-task-charge-${mode}
    COMMAND flow-runtime-smt-test task-charge-${mode}
  )
endforeach()
set_tests_properties(
  flow.runtime-task-charge-observe
  flow.runtime-task-charge-fixed
  flow.runtime-task-charge-protected
  flow.runtime-development-smt
  flow.runtime-topology
  flow.runtime-distinct-cores
  flow.runtime-owner-results
  PROPERTIES
  LABELS integration
  TIMEOUT
  20
  SKIP_RETURN_CODE
  77
)

# The SMT development replay uses source-private runtime placement controls.
add_executable(
  flow-smt-replay "${PROJECT_SOURCE_DIR}/benchmarks/cpu-workloads/smt.cpp"
)
target_link_libraries(
  flow-smt-replay
  PRIVATE flow::runtime flow-operation-control PkgConfig::FlowLiburing
)
target_include_directories(
  flow-smt-replay
  PRIVATE
  "${PROJECT_SOURCE_DIR}/src/runtime"
  "${PROJECT_SOURCE_DIR}/src/cpu/admission"
  "${PROJECT_SOURCE_DIR}/src/cpu/workers"
  "${PROJECT_SOURCE_DIR}/src/cpu/kernels"
  "${PROJECT_SOURCE_DIR}/src/io/uring"
  "${PROJECT_SOURCE_DIR}/src/io/files"
)
set_target_properties(
  flow-smt-replay
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(flow-smt-replay PRIVATE -Wall -Wextra -Wpedantic)

add_executable(flow-prefetch-test adaptive_prefetch.cpp)
find_path(
  flow_prefetch_ut_include boost/ut.hpp
  HINTS "${FLOW_UT_INCLUDE}"
  REQUIRED
)
target_link_libraries(flow-prefetch-test PRIVATE flow::runtime)
target_include_directories(
  flow-prefetch-test
  SYSTEM
  PRIVATE "${flow_prefetch_ut_include}"
)
target_include_directories(
  flow-prefetch-test
  PRIVATE "${PROJECT_SOURCE_DIR}/src/runtime"
)
set_target_properties(
  flow-prefetch-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-prefetch-test
  PRIVATE -Wall -Wextra -Wpedantic -fno-exceptions
)
foreach(
  scenario
  IN
  ITEMS backlog service inconclusive guard-regression boundaries deadline-rates
)
  add_test(
    NAME "flow.prefetch-${scenario}"
    COMMAND flow-prefetch-test "${scenario}"
  )
  set_tests_properties(
    "flow.prefetch-${scenario}"
    PROPERTIES
    LABELS unit
    TIMEOUT
    20
  )
endforeach()

add_subdirectory(consumer)
add_subdirectory(consumer/provider)

get_property(consumer_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
add_test(
  NAME flow.runtime-installed-consumer
  COMMAND
  "${CMAKE_COMMAND}"
  -Devidence_suite=runtime
  "-Devidence_runner=$<TARGET_FILE:flow-ctest-evidence>"
  "-Dproducer_build=${PROJECT_BINARY_DIR}"
  "-Dproducer_libdir=${CMAKE_INSTALL_LIBDIR}"
  "-Dconsumer_source=${CMAKE_CURRENT_SOURCE_DIR}/consumer"
  "-Dmanaged_example_source=${PROJECT_SOURCE_DIR}/tests/native-examples/managed.cpp"
  "-Dmanaged_probe_header=${PROJECT_SOURCE_DIR}/src/runtime/managed_lifecycle_probe.hpp"
  "-Dtest_root=${CMAKE_CURRENT_BINARY_DIR}"
  "-Dgenerator=${CMAKE_GENERATOR}"
  "-Dgenerator_platform=${CMAKE_GENERATOR_PLATFORM}"
  "-Dgenerator_toolset=${CMAKE_GENERATOR_TOOLSET}"
  "-Dmulti_config=${consumer_multi_config}"
  "-Dcompiler=${CMAKE_CXX_COMPILER}"
  "-Dconfig=$<CONFIG>"
  "-Dctest=${CMAKE_CTEST_COMMAND}"
  -P
  "${CMAKE_CURRENT_SOURCE_DIR}/../installed-consumer.cmake"
)
set_tests_properties(
  flow.runtime-installed-consumer
  PROPERTIES
  LABELS consumer
  TIMEOUT
  120
)

add_test(
  NAME flow.runtime-provider-installed
  COMMAND
  "${CMAKE_COMMAND}"
  -Devidence_suite=runtime-provider
  "-Devidence_runner=$<TARGET_FILE:flow-ctest-evidence>"
  "-Dproducer_build=${PROJECT_BINARY_DIR}"
  "-Dproducer_libdir=${CMAKE_INSTALL_LIBDIR}"
  "-Dconsumer_source=${CMAKE_CURRENT_SOURCE_DIR}/consumer/provider"
  "-Dtest_root=${CMAKE_CURRENT_BINARY_DIR}"
  "-Dgenerator=${CMAKE_GENERATOR}"
  "-Dgenerator_platform=${CMAKE_GENERATOR_PLATFORM}"
  "-Dgenerator_toolset=${CMAKE_GENERATOR_TOOLSET}"
  "-Dmulti_config=${consumer_multi_config}"
  "-Dcompiler=${CMAKE_CXX_COMPILER}"
  "-Dconfig=$<CONFIG>"
  "-Dctest=${CMAKE_CTEST_COMMAND}"
  -Dconsumer_parallel=1
  -P
  "${CMAKE_CURRENT_SOURCE_DIR}/../installed-consumer.cmake"
)
set_tests_properties(
  flow.runtime-provider-installed
  PROPERTIES
  LABELS "consumer;provider"
  TIMEOUT
  120
)

option(
  FLOW_BUILD_SATURATED_SMT
  "Build the development-only saturated SMT runner"
  OFF
)
if(FLOW_BUILD_SATURATED_SMT)
  add_executable(
    flow-saturated-smt
    "${PROJECT_SOURCE_DIR}/benchmarks/cpu-workloads/saturated_smt.cpp"
    "${PROJECT_SOURCE_DIR}/benchmarks/cpu-workloads/saturated_avx2.cpp"
    "${PROJECT_SOURCE_DIR}/benchmarks/cpu-workloads/saturated_avx512.cpp"
  )
  set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/benchmarks/cpu-workloads/saturated_avx2.cpp"
    PROPERTIES
    COMPILE_OPTIONS "-mavx2;-mfma"
  )
  set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/benchmarks/cpu-workloads/saturated_avx512.cpp"
    PROPERTIES
    COMPILE_OPTIONS "-mavx512f;-mfma"
  )
  target_link_libraries(
    flow-saturated-smt
    PRIVATE
    flow::runtime
    flow::memory
    flow-operation-control
    PkgConfig::FlowLiburing
  )
  target_include_directories(
    flow-saturated-smt
    PRIVATE
    "${PROJECT_SOURCE_DIR}/src/runtime"
    "${PROJECT_SOURCE_DIR}/src/cpu/admission"
    "${PROJECT_SOURCE_DIR}/src/cpu/workers"
    "${PROJECT_SOURCE_DIR}/src/cpu/kernels"
    "${PROJECT_SOURCE_DIR}/src/io/uring"
    "${PROJECT_SOURCE_DIR}/src/io/files"
  )
  set_target_properties(
    flow-saturated-smt
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(flow-saturated-smt PRIVATE -Wall -Wextra -Wpedantic)
  add_executable(
    flow-saturated-controller-test
    "${PROJECT_SOURCE_DIR}/benchmarks/cpu-workloads/saturated_controller_test.cpp"
  )
  target_compile_features(flow-saturated-controller-test PRIVATE cxx_std_23)
  set_target_properties(
    flow-saturated-controller-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    flow-saturated-controller-test
    PRIVATE -Wall -Wextra -Wpedantic
  )
  add_test(
    NAME flow.saturated-controller
    COMMAND flow-saturated-controller-test
  )
  set_tests_properties(
    flow.saturated-controller
    PROPERTIES
    LABELS unit
    TIMEOUT
    20
  )
endif()
