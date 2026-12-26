option(FLOW_TEST_NAMED_URING "Run the named Linux 7.3 io_uring tests" OFF)

option(
  FLOW_TEST_FETCH_UT "Allow fetching the pinned Boost.UT test dependency"
  OFF
)

find_path(flow_test_ut_include boost/ut.hpp HINTS "${FLOW_UT_INCLUDE}")

if(NOT flow_test_ut_include)
  if(NOT FLOW_TEST_FETCH_UT)
    message(
      FATAL_ERROR
      "Boost.UT headers are required; provide FLOW_UT_INCLUDE or enable FLOW_TEST_FETCH_UT"
    )
  endif()

  include(FetchContent)

  # boost-ext/ut, Boost Software License 1.0; pinned upstream commit.
  FetchContent_Declare(
    flow_ut
    GIT_REPOSITORY https://github.com/boost-ext/ut.git
    GIT_TAG f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c
    SOURCE_SUBDIR header-only-no-cmake
  )
  FetchContent_MakeAvailable(flow_ut)
  set(flow_test_ut_include "${flow_ut_SOURCE_DIR}/include")
endif()

set(FLOW_UT_INCLUDE "${flow_test_ut_include}")

add_subdirectory(native-evidence)
add_test(
  NAME flow.ctest-evidence
  COMMAND
  "${CMAKE_COMMAND}"
  "-Drunner=$<TARGET_FILE:flow-ctest-evidence>"
  "-Dctest=${CMAKE_CTEST_COMMAND}"
  "-Dcontrols=$<TARGET_FILE:flow-evidence-controls>"
  "-Dsource=${CMAKE_CURRENT_SOURCE_DIR}"
  "-Dtest_root=${CMAKE_CURRENT_BINARY_DIR}"
  -P
  "${CMAKE_CURRENT_SOURCE_DIR}/native-evidence/process-controls.cmake"
)
set_tests_properties(flow.ctest-evidence PROPERTIES LABELS unit TIMEOUT 20)

include(UringBaseline.cmake)
if(TARGET flow-linux-uring)
  configure_uring_fixture(
    "${PROJECT_BINARY_DIR}/tests/uring-device-fixture/baseline.hpp"
  )
endif()
if(FLOW_TEST_NAMED_URING AND (NOT TARGET flow-runtime OR NOT FLOW_LIBURING_VERSION STREQUAL uring_baseline_liburing OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$"))
  message(
    FATAL_ERROR
    "The named io_uring tests require the Linux x86-64 runtime and liburing ${uring_baseline_liburing}."
  )
endif()
if(FLOW_TEST_NAMED_URING)
  require_named_uring("${FLOW_LIBURING_VERSION}")
endif()
if(TARGET flow-linux-uring)
  configure_uring_fixture(
    "${PROJECT_BINARY_DIR}/tests/uring-fixture/baseline.hpp"
  )
endif()
add_test(
  NAME flow.uring-baseline-selection
  COMMAND
  "${CMAKE_COMMAND}"
  -P
  "${CMAKE_CURRENT_SOURCE_DIR}/test-uring-baseline.cmake"
)
set_tests_properties(
  flow.uring-baseline-selection
  PROPERTIES
  LABELS unit
  TIMEOUT
  20
)

add_subdirectory(stop)
add_subdirectory(execution)
if(TARGET flow::execution)
  add_subdirectory(execution-v2)
endif()
add_subdirectory(control)
add_subdirectory(hosted)
include(consumer/queue.cmake)
add_queue_tests(flow "${CMAKE_CURRENT_SOURCE_DIR}/consumer")
set(
  try_schedule_audit_script "${PROJECT_SOURCE_DIR}/src/try_schedule/audit.cmake"
)
if(FLOW_ENABLE_TRY_SCHEDULE)
  add_subdirectory(try_schedule)
endif()

add_executable(
  flow-erased-test consumer/erased.cpp consumer/erased-allocation.cpp
)
target_link_libraries(flow-erased-test PRIVATE flow::core)
set_target_properties(
  flow-erased-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-erased-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)
add_test(NAME flow.erased COMMAND flow-erased-test)
set_tests_properties(flow.erased PROPERTIES LABELS unit TIMEOUT 10)

add_executable(
  flow-cleanup-test consumer/cleanup.cpp consumer/erased-allocation.cpp
)
target_link_libraries(flow-cleanup-test PRIVATE flow::extensions)
set_target_properties(
  flow-cleanup-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-cleanup-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)
add_test(NAME flow.cleanup COMMAND flow-cleanup-test)
set_tests_properties(flow.cleanup PROPERTIES LABELS unit TIMEOUT 10)

add_executable(flow-version-test)
target_sources(flow-version-test PRIVATE consumer/main.cpp)
target_link_libraries(flow-version-test PRIVATE flow::core)
set_target_properties(
  flow-version-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-version-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)

add_test(NAME flow.version COMMAND flow-version-test)
set_tests_properties(flow.version PROPERTIES LABELS unit TIMEOUT 10)

get_property(consumer_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
include(CoreConsumer.cmake)
add_flow_core_consumer("$<TARGET_FILE:flow-ctest-evidence>")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU" AND NOT CMAKE_CROSSCOMPILING)
  include(CheckCXXSymbolExists)
  check_cxx_symbol_exists(__GLIBC__ "features.h" static_audit_glibc)
  if(static_audit_glibc)
    add_test(
      NAME flow.static-installed-consumer
      COMMAND
      "${CMAKE_COMMAND}"
      -Devidence_suite=static
      "-Devidence_runner=$<TARGET_FILE:flow-ctest-evidence>"
      "-Dproducer_build=${PROJECT_BINARY_DIR}"
      "-Dproducer_libdir=${CMAKE_INSTALL_LIBDIR}"
      "-Dconsumer_source=${CMAKE_CURRENT_SOURCE_DIR}/static"
      "-Dtest_root=${CMAKE_CURRENT_BINARY_DIR}"
      "-Dgenerator=${CMAKE_GENERATOR}"
      "-Dgenerator_platform=${CMAKE_GENERATOR_PLATFORM}"
      "-Dgenerator_toolset=${CMAKE_GENERATOR_TOOLSET}"
      "-Dmulti_config=${consumer_multi_config}"
      "-Dcompiler=${CMAKE_CXX_COMPILER}"
      "-Dconfig=$<CONFIG>"
      "-Dctest=${CMAKE_CTEST_COMMAND}"
      "-Dexpect_runtime=$<TARGET_EXISTS:flow-runtime>"
      "-Dconsumer_named_uring=${FLOW_TEST_NAMED_URING}"
      -Dconsumer_parallel=2
      -P
      "${CMAKE_CURRENT_SOURCE_DIR}/installed-consumer.cmake"
    )
    set_tests_properties(
      flow.static-installed-consumer
      PROPERTIES
      LABELS "consumer;static"
      TIMEOUT
      120
    )
  endif()
endif()
if(FLOW_TEST_NAMED_URING)
  if(NOT TEST flow.static-installed-consumer)
    message(
      FATAL_ERROR "The named io_uring tests require the installed STATIC audit."
    )
  endif()
  set_property(
    TEST flow.static-installed-consumer
    APPEND
    PROPERTY
    LABELS named-uring
  )
endif()

if(CMAKE_GENERATOR MATCHES "^Ninja" AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU" AND NOT CMAKE_CROSSCOMPILING)
  set(package_args
    "-Dproducer_build=${PROJECT_BINARY_DIR}"
    "-Dconfig=$<CONFIG>"
    "-Dtest_root=${CMAKE_CURRENT_BINARY_DIR}"
    "-Dcompiler=${CMAKE_CXX_COMPILER}"
  )
  foreach(case IN ITEMS
      release-exceptions multi-release-exceptions global-exceptions
      release-rtti multi-release-rtti global-rtti multi-custom-rtti)
    add_test(
      NAME flow.package-configurations.${case}
      COMMAND "${CMAKE_COMMAND}" ${package_args} "-Dcase=${case}"
              -P "${CMAKE_CURRENT_SOURCE_DIR}/package-rejection.cmake"
    )
    set_tests_properties(flow.package-configurations.${case} PROPERTIES
      LABELS "consumer;package;package-negative" TIMEOUT 45)
  endforeach()

  add_test(
    NAME flow.package-configurations
    COMMAND "${CMAKE_COMMAND}" ${package_args}
      -Devidence_suite=package-configurations
      "-Devidence_runner=$<TARGET_FILE:flow-ctest-evidence>"
      "-Dctest=${CMAKE_CTEST_COMMAND}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/package-configurations.cmake"
  )
  # Leave a separate budget for the producer before the nested consumer.
  set_tests_properties(flow.package-configurations PROPERTIES
    LABELS "consumer;package" PROCESSORS 2 TIMEOUT 480)
endif()

add_subdirectory(memory)
add_subdirectory(graph)
add_subdirectory(cpu)
add_subdirectory(io)
if(TARGET flow-linux-net)
  add_subdirectory(net)
endif()
if(TARGET flow-runtime)
  add_subdirectory(runtime)
endif()
if(TARGET flow-transport)
  add_subdirectory(transport)
endif()
if(TARGET flow-compiler)
  add_subdirectory(compiler)
endif()
