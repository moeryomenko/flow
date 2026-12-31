find_package(Threads REQUIRED)

set(
  FLOW_UT_INCLUDE ""
  CACHE
  PATH "Directory containing the pinned boost/ut.hpp"
)
find_path(
  flow_admission_ut_include boost/ut.hpp
  HINTS "${FLOW_UT_INCLUDE}"
  REQUIRED
)

add_executable(flow-cpu-admission-test admission.cpp)
target_include_directories(
  flow-cpu-admission-test
  SYSTEM
  PRIVATE "${flow_admission_ut_include}"
)
target_link_libraries(
  flow-cpu-admission-test
  PRIVATE flow-cpu-admission Threads::Threads
)
set_target_properties(
  flow-cpu-admission-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-cpu-admission-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic;-fno-exceptions>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4;/EHs-;/EHc->"
)

add_test(NAME flow.cpu.admission-model COMMAND flow-cpu-admission-test model)
add_test(NAME flow.cpu.admission-races COMMAND flow-cpu-admission-test races)
set_tests_properties(
  flow.cpu.admission-model flow.cpu.admission-races
  PROPERTIES
  LABELS unit
  TIMEOUT
  20
)

add_executable(flow-cpu-grants-test grants.cpp)
target_include_directories(
  flow-cpu-grants-test
  SYSTEM
  PRIVATE "${flow_admission_ut_include}"
)
target_link_libraries(
  flow-cpu-grants-test
  PRIVATE flow-cpu-admission Threads::Threads
)
set_target_properties(
  flow-cpu-grants-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-cpu-grants-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic;-fno-exceptions>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4;/EHs-;/EHc->"
)
add_test(NAME flow.cpu.grants-model COMMAND flow-cpu-grants-test model)
add_test(NAME flow.cpu.grants-races COMMAND flow-cpu-grants-test races)
set_tests_properties(
  flow.cpu.grants-model flow.cpu.grants-races
  PROPERTIES
  LABELS unit
  TIMEOUT
  20
)

add_executable(flow-cpu-workers-test workers.cpp)
target_include_directories(
  flow-cpu-workers-test
  SYSTEM
  PRIVATE "${flow_admission_ut_include}"
)
target_include_directories(
  flow-cpu-workers-test
  PRIVATE
  "${PROJECT_SOURCE_DIR}/src/cpu/workers"
  "${PROJECT_SOURCE_DIR}/src/cpu/admission"
  "${PROJECT_SOURCE_DIR}/src/control"
)
target_link_libraries(flow-cpu-workers-test PRIVATE flow::hosted)
set_target_properties(
  flow-cpu-workers-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-cpu-workers-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)
add_test(NAME flow.cpu.workers COMMAND flow-cpu-workers-test)
set_tests_properties(flow.cpu.workers PROPERTIES LABELS unit TIMEOUT 20)
add_test(NAME flow.cpu.grants-fabric COMMAND flow-cpu-workers-test grants)
set_tests_properties(
  flow.cpu.grants-fabric
  PROPERTIES
  LABELS integration
  TIMEOUT
  20
)

set(
  FLOW_UT_INCLUDE ""
  CACHE
  PATH "Directory containing the pinned boost/ut.hpp"
)
find_path(
  flow_arbitration_ut_include boost/ut.hpp
  HINTS "${FLOW_UT_INCLUDE}"
  REQUIRED
)

add_executable(flow-cpu-arbitration-test arbitration.cpp)
target_include_directories(
  flow-cpu-arbitration-test
  SYSTEM
  PRIVATE "${flow_arbitration_ut_include}"
)
target_include_directories(
  flow-cpu-arbitration-test
  PRIVATE
  "${PROJECT_SOURCE_DIR}/src/cpu/workers"
  "${PROJECT_SOURCE_DIR}/src/cpu/admission"
  "${PROJECT_SOURCE_DIR}/src/control"
)
target_link_libraries(flow-cpu-arbitration-test PRIVATE flow::hosted)
set_target_properties(
  flow-cpu-arbitration-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-cpu-arbitration-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)
add_test(
  NAME flow.cpu.arbitration-differential
  COMMAND flow-cpu-arbitration-test
)
set_tests_properties(
  flow.cpu.arbitration-differential
  PROPERTIES
  LABELS unit
  TIMEOUT
  20
)

set(
  FLOW_UT_INCLUDE ""
  CACHE
  PATH "Directory containing the pinned boost/ut.hpp"
)
find_path(flow_cpu_ut_include boost/ut.hpp HINTS "${FLOW_UT_INCLUDE}" REQUIRED)

add_executable(flow-cpu-kernels-test kernels.cpp)
target_include_directories(
  flow-cpu-kernels-test
  SYSTEM
  PRIVATE "${flow_cpu_ut_include}"
)
target_link_libraries(flow-cpu-kernels-test PRIVATE flow::hosted)
target_include_directories(
  flow-cpu-kernels-test
  PRIVATE "${PROJECT_SOURCE_DIR}/src/cpu/kernels"
)
set_target_properties(
  flow-cpu-kernels-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
add_test(NAME flow.cpu.kernels-policy COMMAND flow-cpu-kernels-test policy)
add_test(NAME flow.cpu.kernels-native COMMAND flow-cpu-kernels-test native)
set_tests_properties(
  flow.cpu.kernels-policy flow.cpu.kernels-native
  PROPERTIES
  LABELS unit
  TIMEOUT
  20
)
set_tests_properties(flow.cpu.kernels-native PROPERTIES SKIP_RETURN_CODE 77)

function(flow_cpu_primitive_test name)
  set(target "flow-cpu-${name}-test")
  add_executable("${target}" ${ARGN})
  target_include_directories("${target}" SYSTEM PRIVATE "${flow_cpu_ut_include}")
  target_include_directories("${target}" PRIVATE "${PROJECT_SOURCE_DIR}/src/cpu/kernels")
  target_link_libraries("${target}" PRIVATE flow::hosted)
  set_target_properties("${target}" PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON
    INTERPROCEDURAL_OPTIMIZATION OFF)
  add_test(NAME "flow.cpu.${name}" COMMAND "${target}")
  set_tests_properties("flow.cpu.${name}" PROPERTIES LABELS unit TIMEOUT 20)
endfunction()

flow_cpu_primitive_test(primitives primitives.cpp)
flow_cpu_primitive_test(adaptive adaptive.cpp)
if(TARGET flow-kernel-reduce-avx2)
  set_source_files_properties(amac-avx2.cpp PROPERTIES COMPILE_OPTIONS
    "-march=x86-64;-mavx2;-mno-fma;-mno-avx512f;-fno-lto")
  flow_cpu_primitive_test(amac amac-check.cpp amac-avx2.cpp)
  flow_cpu_primitive_test(reduce reduce-check.cpp)
  flow_cpu_primitive_test(refill refill-check.cpp)
  set_tests_properties(flow.cpu.amac flow.cpu.reduce flow.cpu.refill
    PROPERTIES SKIP_RETURN_CODE 77)
endif()
