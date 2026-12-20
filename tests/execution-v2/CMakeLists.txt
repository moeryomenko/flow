set(execution_test_standard 23)
if(NOT SCHED_FLOW_EXECUTION_PROFILE STREQUAL "portable")
  set(execution_test_standard 26)
endif()

function(check_native_await variant diagnostic)
  set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
  try_compile(accepted
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/native-await-fail.cpp"
    COMPILE_DEFINITIONS "-D${variant}"
    CMAKE_FLAGS "-DCMAKE_CXX_SCAN_FOR_MODULES=OFF"
    CXX_STANDARD ${execution_test_standard}
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    LOG_DESCRIPTION "Check native co_await: ${variant}"
    NO_CACHE
    OUTPUT_VARIABLE compiler_output)
  if(diagnostic STREQUAL "")
    if(NOT accepted)
      message(FATAL_ERROR "${variant}: expected native co_await to compile\n${compiler_output}")
    endif()
  elseif(accepted OR NOT compiler_output MATCHES "native-await-fail[.]cpp[^\n]*[Ee]rror[^\n]*(${diagnostic})"
      OR compiler_output MATCHES "internal compiler error|PLEASE submit a bug report|Stack dump")
    message(FATAL_ERROR "${variant}: expected a native co_await diagnostic\n${compiler_output}")
  endif()
endfunction()

check_native_await(BETTER_MEMBER "")
check_native_await(EQUAL_RANK "[Aa]mbiguous|more than one")
check_native_await(DELETED_MEMBER "[Dd]eleted")
check_native_await(DELETED_ADL "[Dd]eleted")
check_native_await(DELETED_ONLY "[Dd]eleted")
check_native_await(PRIVATE_MEMBER "[Pp]rivate|inaccessible")
check_native_await(INVALID_WINNER "await_ready|structure|class or union|class type")
check_native_await(AMBIGUOUS_MEMBER "[Aa]mbiguous|multiple base")
check_native_await(AMBIGUOUS_INHERITED "[Aa]mbiguous|more than one")
check_native_await(AMBIGUOUS_ADL "[Aa]mbiguous|more than one")
check_native_await(INVALID_TRANSFORM "await_transform|conversion|convert")

foreach(case IN ITEMS protocol domains algorithms inline-cost transitions fan-in bulk scope coroutine let-incomplete
    parallel parallel-replacement task-scheduler-allocator)
  set(target "sched-flow-execution-${case}")
  add_executable("${target}" "${case}.cpp")
  target_link_libraries("${target}" PRIVATE sched_flow::execution)
  set_target_properties("${target}" PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options("${target}" PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
  add_test(NAME "sched-flow.execution.${case}" COMMAND "${target}")
  set_tests_properties("sched-flow.execution.${case}" PROPERTIES LABELS unit TIMEOUT 15)
endforeach()

add_executable(sched-flow-execution-domain-transform consumer/domain-transform.cpp)
target_link_libraries(sched-flow-execution-domain-transform PRIVATE sched_flow::execution)
set_target_properties(sched-flow-execution-domain-transform PROPERTIES
  CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
add_test(NAME sched-flow.execution.domain-transform COMMAND sched-flow-execution-domain-transform)
set_tests_properties(sched-flow.execution.domain-transform PROPERTIES LABELS unit TIMEOUT 15)

add_executable(sched-flow-execution-parallel-backend parallel-backend.cpp)
target_link_libraries(sched-flow-execution-parallel-backend PRIVATE sched_flow::execution)
set_target_properties(sched-flow-execution-parallel-backend PROPERTIES
  CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
target_compile_options(sched-flow-execution-parallel-backend PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND
   CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
  if(SCHED_FLOW_STANDARD_LIBRARY STREQUAL "libc++")
    set(hosted_arm_symbol _ZN10sched_flow13native_detail22hosted_parallel_access11help_or_armEPvRNSt3__16atomicIjEE)
  else()
    set(hosted_arm_symbol _ZN10sched_flow13native_detail22hosted_parallel_access11help_or_armEPvRSt6atomicIjE)
  endif()
  target_compile_definitions(sched-flow-execution-parallel-backend PRIVATE
    TEST_PARALLEL_FAULTS "HOSTED_ARM_SYMBOL=\"${hosted_arm_symbol}\"")
  target_link_options(sched-flow-execution-parallel-backend PRIVATE
    "LINKER:--wrap=_ZN10sched_flow13native_detail22hosted_parallel_access7publishERNS0_17fixed_thread_poolERNS0_20hosted_parallel_workE"
    "LINKER:--wrap=${hosted_arm_symbol}"
    "LINKER:--wrap=_ZnwmSt11align_val_t")
endif()
foreach(case IN ITEMS coverage overlap nested nested-two nested-eight nested-events
    nested-delayed-eight faults stress erasure)
  add_test(NAME "sched-flow.execution.parallel-backend.${case}"
    COMMAND sched-flow-execution-parallel-backend "${case}")
  set_tests_properties("sched-flow.execution.parallel-backend.${case}"
    PROPERTIES LABELS integration TIMEOUT 20)
endforeach()

add_executable(sched-flow-parallel-benchmark EXCLUDE_FROM_ALL parallel-benchmark.cpp)
target_link_libraries(sched-flow-parallel-benchmark PRIVATE sched_flow::execution)
target_compile_definitions(sched-flow-parallel-benchmark PRIVATE
  SCHED_FLOW_BENCH_POOL_SETTINGS)
set_target_properties(sched-flow-parallel-benchmark PROPERTIES
  CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
target_compile_options(sched-flow-parallel-benchmark PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")

# The observer must remain opaque even when the coroutine test uses IPO.
add_library(sched-flow-coroutine-observer OBJECT
  coroutine-observer.cpp coroutine-unwind.cpp)
target_link_libraries(sched-flow-coroutine-observer PRIVATE sched_flow::execution)
set_target_properties(sched-flow-coroutine-observer PROPERTIES
  INTERPROCEDURAL_OPTIMIZATION OFF CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON)
target_compile_options(sched-flow-coroutine-observer PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
target_sources(sched-flow-execution-coroutine PRIVATE
  $<TARGET_OBJECTS:sched-flow-coroutine-observer>)

if(SCHED_FLOW_EXECUTION_PROFILE STREQUAL "strict")
  target_compile_definitions(sched-flow-execution-protocol PRIVATE
    SCHED_FLOW_CHECK_CONSTEXPR)
  target_compile_definitions(sched-flow-execution-coroutine PRIVATE
    SCHED_FLOW_CHECK_CONSTEXPR)
endif()

find_package(Threads REQUIRED)
add_executable(sched-flow-execution-registry-test profile-registry.cpp)
target_compile_features(sched-flow-execution-registry-test PRIVATE cxx_std_23)
set_target_properties(sched-flow-execution-registry-test PROPERTIES CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
target_include_directories(sched-flow-execution-registry-test PRIVATE
  "${PROJECT_BINARY_DIR}/src/execution")
target_link_libraries(sched-flow-execution-registry-test PRIVATE
  sched-flow-execution-profile-registry Threads::Threads)
add_test(NAME sched-flow.execution.registry-selection
  COMMAND sched-flow-execution-registry-test)
set_tests_properties(sched-flow.execution.registry-selection PROPERTIES LABELS unit TIMEOUT 15)

# Verify independently linked ELF DSOs cannot isolate incompatible profiles
# with -Bsymbolic. The common registry is linked exactly as for consumers.
set(profile_packs_probe FALSE)
if("cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
  set(profile_packs_probe_definitions -DSCHED_FLOW_EXECUTION_CXX26_PACKS=1)
  set(profile_packs_probe_link_options)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND SCHED_FLOW_STANDARD_LIBRARY STREQUAL "libc++")
    list(APPEND profile_packs_probe_definitions -fexperimental-library)
    set(profile_packs_probe_link_options LINK_OPTIONS -fexperimental-library)
  endif()
  try_compile(profile_packs_probe
    SOURCES "${PROJECT_SOURCE_DIR}/src/execution/constexpr.cpp"
    COMPILE_DEFINITIONS ${profile_packs_probe_definitions}
    ${profile_packs_probe_link_options}
    CMAKE_FLAGS "-DCMAKE_CXX_SCAN_FOR_MODULES=OFF" "-DCMAKE_CXX_MODULE_STD=OFF"
      "-DINCLUDE_DIRECTORIES:STRING=${PROJECT_SOURCE_DIR}/include"
    CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    LOG_DESCRIPTION "Check C++26 capabilities for profile mixing tests"
    OUTPUT_VARIABLE profile_packs_probe_output NO_CACHE)
  if(NOT profile_packs_probe)
    message(STATUS "C++26 profile mixing tests unavailable: capability probe failed; see CMake configure log")
  endif()
else()
  message(STATUS "C++26 profile mixing tests unavailable: compiler has no C++26 mode")
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
   CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
  set(profile_dso_variants portable portable2)
  if(profile_packs_probe)
    list(APPEND profile_dso_variants compat)
  endif()
  foreach(profile IN LISTS profile_dso_variants)
    add_library(sched-flow-profile-dso-${profile} SHARED
      "profile-dso/${profile}.cpp" "${PROJECT_SOURCE_DIR}/src/execution/profile-guard.cpp")
    target_include_directories(sched-flow-profile-dso-${profile} PRIVATE
      "${PROJECT_SOURCE_DIR}/include" "${PROJECT_BINARY_DIR}/src/execution")
    target_link_libraries(sched-flow-profile-dso-${profile} PRIVATE
      sched-flow-execution-profile-registry)
    target_link_options(sched-flow-profile-dso-${profile} PRIVATE "LINKER:-Bsymbolic")
    set_target_properties(sched-flow-profile-dso-${profile} PROPERTIES
      CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
    target_compile_options(sched-flow-profile-dso-${profile} PRIVATE -Wall -Wextra -Wpedantic)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND SCHED_FLOW_STANDARD_LIBRARY STREQUAL "libc++")
      target_compile_options(sched-flow-profile-dso-${profile} PRIVATE -fexperimental-library)
      target_link_options(sched-flow-profile-dso-${profile} PRIVATE -fexperimental-library)
    endif()
  endforeach()
  target_compile_features(sched-flow-profile-dso-portable PRIVATE cxx_std_23)
  target_compile_features(sched-flow-profile-dso-portable2 PRIVATE cxx_std_23)
  if(profile_packs_probe)
    target_compile_features(sched-flow-profile-dso-compat PRIVATE cxx_std_26)
    target_compile_definitions(sched-flow-profile-dso-compat PRIVATE SCHED_FLOW_EXECUTION_CXX26_PACKS=1)
    add_executable(sched-flow-profile-dso-test profile-dso/main.cpp)
    set_target_properties(sched-flow-profile-dso-test PROPERTIES
      CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
    target_link_libraries(sched-flow-profile-dso-test PRIVATE
      sched-flow-profile-dso-portable sched-flow-profile-dso-compat)
  endif()
  add_executable(sched-flow-profile-dso-compatible profile-dso/main.cpp)
  set_target_properties(sched-flow-profile-dso-compatible PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
  target_link_libraries(sched-flow-profile-dso-compatible PRIVATE
    sched-flow-profile-dso-portable sched-flow-profile-dso-portable2)
  add_test(NAME sched-flow.execution.profile-dso-compatible
    COMMAND sched-flow-profile-dso-compatible)
  set_tests_properties(sched-flow.execution.profile-dso-compatible
    PROPERTIES LABELS integration TIMEOUT 15)
  add_executable(sched-flow-execution-registry-lifetime profile-dso/registry-lifetime.cpp)
  target_link_libraries(sched-flow-execution-registry-lifetime PRIVATE ${CMAKE_DL_LIBS})
  add_dependencies(sched-flow-execution-registry-lifetime sched-flow-execution-profile-registry)
  add_test(NAME sched-flow.execution.registry-lifetime
    COMMAND sched-flow-execution-registry-lifetime $<TARGET_FILE:sched-flow-execution-profile-registry>)
  set_tests_properties(sched-flow.execution.registry-lifetime PROPERTIES LABELS integration TIMEOUT 15)

  add_executable(sched-flow-profile-dso-late profile-dso/late-load.cpp)
  set_target_properties(sched-flow-profile-dso-late sched-flow-execution-registry-lifetime
    PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
  target_link_libraries(sched-flow-profile-dso-late PRIVATE ${CMAKE_DL_LIBS})
  add_dependencies(sched-flow-profile-dso-late
    sched-flow-profile-dso-portable sched-flow-profile-dso-portable2)
  foreach(mode IN ITEMS live reload)
    add_test(NAME sched-flow.execution.profile-dso-${mode}-compatible
      COMMAND sched-flow-profile-dso-late ${mode}
        $<TARGET_FILE:sched-flow-profile-dso-portable>
        $<TARGET_FILE:sched-flow-profile-dso-portable2>)
    set_tests_properties(sched-flow.execution.profile-dso-${mode}-compatible
      PROPERTIES LABELS integration TIMEOUT 15)
    if(profile_packs_probe)
      add_dependencies(sched-flow-profile-dso-late sched-flow-profile-dso-compat)
      add_test(NAME sched-flow.execution.profile-dso-${mode}-mismatch
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/profile-dso/mismatch.py"
          $<TARGET_FILE:sched-flow-profile-dso-late> ${mode}
          $<TARGET_FILE:sched-flow-profile-dso-portable>
          $<TARGET_FILE:sched-flow-profile-dso-compat>)
      set_tests_properties(sched-flow.execution.profile-dso-${mode}-mismatch
        PROPERTIES LABELS integration TIMEOUT 15)
    endif()
  endforeach()
  if(profile_packs_probe)
    add_test(NAME sched-flow.execution.profile-dso-mismatch
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/profile-dso/mismatch.py"
        $<TARGET_FILE:sched-flow-profile-dso-test>)
    set_tests_properties(sched-flow.execution.profile-dso-mismatch
      PROPERTIES LABELS integration TIMEOUT 15)
  endif()
endif()

add_test(NAME sched-flow.execution.scope.unjoined
  COMMAND sched-flow-execution-scope unjoined)
set_tests_properties(sched-flow.execution.scope.unjoined PROPERTIES LABELS unit TIMEOUT 10)
add_test(NAME sched-flow.execution.parallel-replacement.missing
  COMMAND sched-flow-execution-parallel-replacement missing)
set_tests_properties(sched-flow.execution.parallel-replacement.missing PROPERTIES LABELS unit TIMEOUT 10)

add_executable(sched-flow-execution-hosted-test hosted.cpp)
target_link_libraries(sched-flow-execution-hosted-test PRIVATE sched_flow::execution_hosted)
set_target_properties(sched-flow-execution-hosted-test PROPERTIES
  CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
target_compile_options(sched-flow-execution-hosted-test PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
add_test(NAME sched-flow.execution.hosted COMMAND sched-flow-execution-hosted-test)
set_tests_properties(sched-flow.execution.hosted PROPERTIES LABELS integration TIMEOUT 20)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
  add_library(sched-flow-execution-cpu-gate OBJECT cpu-gate.cpp)
  target_link_libraries(sched-flow-execution-cpu-gate PRIVATE
    sched_flow::core sched-flow-operation-control)
  target_include_directories(sched-flow-execution-cpu-gate PRIVATE
    "${PROJECT_SOURCE_DIR}/src/cpu/workers" "${PROJECT_SOURCE_DIR}/src/cpu/admission")
  set_target_properties(sched-flow-execution-cpu-gate PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options(sched-flow-execution-cpu-gate PRIVATE -Wall -Wextra -Wpedantic)
  set(wrap_cpu_publication "LINKER:--wrap=_ZN10sched_flow3cpu7workers6fabric7publishERKNS1_4workEb")
  target_link_options(sched-flow-execution-hosted-test PRIVATE "${wrap_cpu_publication}")
  target_link_libraries(sched-flow-execution-hosted-test PRIVATE sched-flow-execution-cpu-gate)
  target_compile_definitions(sched-flow-execution-hosted-test PRIVATE TEST_NATIVE_CPU_GATE)
endif()

if(TARGET sched_flow::execution_runtime)
  add_executable(sched-flow-execution-runtime-test runtime.cpp)
  target_link_libraries(sched-flow-execution-runtime-test PRIVATE sched_flow::execution_runtime)
  set_target_properties(sched-flow-execution-runtime-test PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options(sched-flow-execution-runtime-test PRIVATE -Wall -Wextra -Wpedantic)
  target_link_options(sched-flow-execution-runtime-test PRIVATE
    "LINKER:--wrap=_ZN10sched_flow14runtime_detail5state7wake_ioEv"
    "LINKER:--wrap=_ZN10sched_flow15runtime_control6submitERKNS_14runtime_detail7io_workE"
    "${wrap_cpu_publication}")
  target_sources(sched-flow-execution-runtime-test PRIVATE io-gate.cpp)
  target_link_libraries(sched-flow-execution-runtime-test PRIVATE
    sched-flow-execution-cpu-gate sched-flow-operation-control PkgConfig::SchedFlowLiburing)
  target_include_directories(sched-flow-execution-runtime-test PRIVATE
    "${PROJECT_SOURCE_DIR}/src/runtime" "${PROJECT_SOURCE_DIR}/src/cpu/admission"
    "${PROJECT_SOURCE_DIR}/src/cpu/workers" "${PROJECT_SOURCE_DIR}/src/cpu/kernels"
    "${PROJECT_SOURCE_DIR}/src/io/uring" "${PROJECT_SOURCE_DIR}/src/io/files")
  add_test(NAME sched-flow.execution.runtime COMMAND sched-flow-execution-runtime-test)
  set_tests_properties(sched-flow.execution.runtime PROPERTIES LABELS "integration;native" TIMEOUT 25)
endif()

get_property(consumer_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
add_test(NAME sched-flow.execution.installed-consumer
  COMMAND "${CMAKE_COMMAND}" -Devidence_suite=execution
    "-Devidence_python=${Python3_EXECUTABLE}"
    "-Dproducer_build=${PROJECT_BINARY_DIR}"
    "-Dproducer_libdir=${CMAKE_INSTALL_LIBDIR}"
    "-Dconsumer_source=${CMAKE_CURRENT_SOURCE_DIR}/consumer"
    "-Dexecution_example_source=${PROJECT_SOURCE_DIR}/examples/execution.cpp"
    "-Dexpect_runtime=$<TARGET_EXISTS:sched_flow::execution_runtime>"
    "-Dexecution_signal=$<TARGET_EXISTS:sched_flow::try_schedule>"
    "-Dconsumer_named_uring=${SCHED_FLOW_TEST_NAMED_URING}"
    "-Dexecution_replacement_source=${CMAKE_CURRENT_SOURCE_DIR}/parallel-replacement.cpp"
    "-Dtest_root=${CMAKE_CURRENT_BINARY_DIR}"
    "-Dgenerator=${CMAKE_GENERATOR}"
    "-Dgenerator_platform=${CMAKE_GENERATOR_PLATFORM}"
    "-Dgenerator_toolset=${CMAKE_GENERATOR_TOOLSET}"
    "-Dmulti_config=${consumer_multi_config}"
    "-Dcompiler=${CMAKE_CXX_COMPILER}"
    "-Dconfig=$<CONFIG>"
    "-Dctest=${CMAKE_CTEST_COMMAND}"
    -P "${PROJECT_SOURCE_DIR}/tests/installed-consumer.cmake")
set_tests_properties(sched-flow.execution.installed-consumer PROPERTIES
  LABELS consumer TIMEOUT 90)

add_executable(sched-flow-execution-profile profile.cpp)
target_link_libraries(sched-flow-execution-profile PRIVATE sched_flow::execution)
set_target_properties(sched-flow-execution-profile PROPERTIES
  CXX_STANDARD ${execution_test_standard} CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
target_compile_definitions(sched-flow-execution-profile PRIVATE
  EXPECT_CXX${execution_test_standard})
add_test(NAME sched-flow.execution.profile COMMAND sched-flow-execution-profile)
set_tests_properties(sched-flow.execution.profile PROPERTIES LABELS unit TIMEOUT 15)
# Select the language level for this profile's own tests explicitly.
get_property(execution_test_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(execution_test_target IN LISTS execution_test_targets)
  set_target_properties("${execution_test_target}" PROPERTIES
    CXX_STANDARD ${execution_test_standard} CXX_STANDARD_REQUIRED ON)
endforeach()

# Exercise a common profile across language modes and reject mismatched profiles.
if(SCHED_FLOW_EXECUTION_PROFILE STREQUAL "portable" AND
   "cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
  add_library(sched-flow-execution-mix-23 OBJECT profile-mix/mixed-23.cpp)
  target_link_libraries(sched-flow-execution-mix-23 PRIVATE sched_flow::execution)
  set_target_properties(sched-flow-execution-mix-23 PROPERTIES
    CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
  add_library(sched-flow-execution-mix-26 OBJECT profile-mix/mixed-26.cpp)
  target_link_libraries(sched-flow-execution-mix-26 PRIVATE sched_flow::execution)
  set_target_properties(sched-flow-execution-mix-26 PROPERTIES
    CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
  add_executable(sched-flow-execution-profile-mix
    $<TARGET_OBJECTS:sched-flow-execution-mix-23> $<TARGET_OBJECTS:sched-flow-execution-mix-26>)
  target_link_libraries(sched-flow-execution-profile-mix PRIVATE sched_flow::execution)
  add_test(NAME sched-flow.execution.profile-mix COMMAND sched-flow-execution-profile-mix)
  set_tests_properties(sched-flow.execution.profile-mix PROPERTIES LABELS integration TIMEOUT 20)

  if(profile_packs_probe)
    add_library(sched-flow-execution-mix-incompatible OBJECT profile-mix/mixed-26.cpp)
    set_target_properties(sched-flow-execution-mix-incompatible PROPERTIES EXCLUDE_FROM_ALL TRUE)
    target_link_libraries(sched-flow-execution-mix-incompatible PRIVATE sched_flow::execution)
    target_compile_definitions(sched-flow-execution-mix-incompatible PRIVATE SCHED_FLOW_EXECUTION_CXX26_PACKS=1)
    set_target_properties(sched-flow-execution-mix-incompatible PROPERTIES
      CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
    add_executable(sched-flow-execution-profile-mismatch EXCLUDE_FROM_ALL
      $<TARGET_OBJECTS:sched-flow-execution-mix-23> $<TARGET_OBJECTS:sched-flow-execution-mix-incompatible>)
    target_link_libraries(sched-flow-execution-profile-mismatch PRIVATE sched_flow::execution)
    add_test(NAME sched-flow.execution.profile-mismatch
      COMMAND "${CMAKE_COMMAND}" "-Dbuild_dir=${CMAKE_BINARY_DIR}" "-Dconfig=$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/profile-mix/check-mismatch.cmake")
    set_tests_properties(sched-flow.execution.profile-mismatch PROPERTIES LABELS integration TIMEOUT 90)
  endif()
endif()

if(SCHED_FLOW_EXECUTION_PROFILE STREQUAL "portable" AND
   "cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
  add_executable(sched-flow-execution-let-incomplete-cxx26 let-incomplete.cpp)
  target_link_libraries(sched-flow-execution-let-incomplete-cxx26 PRIVATE sched_flow::execution)
  set_target_properties(sched-flow-execution-let-incomplete-cxx26 PROPERTIES
    CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options(sched-flow-execution-let-incomplete-cxx26 PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
  add_test(NAME sched-flow.execution.let-incomplete-cxx26
    COMMAND sched-flow-execution-let-incomplete-cxx26)
  set_tests_properties(sched-flow.execution.let-incomplete-cxx26
    PROPERTIES LABELS unit TIMEOUT 10)
endif()
