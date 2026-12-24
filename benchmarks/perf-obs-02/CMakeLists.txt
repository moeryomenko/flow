cmake_minimum_required(VERSION 4.4)
project(PerfObs02 LANGUAGES CXX)

find_package(flow CONFIG REQUIRED COMPONENTS runtime)

option(PERF_OBS_02_RUNTIME_COUNTERS "Link the private diagnostic runtime" OFF)

include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_LIBRARIES flow::runtime)
unset(PERF_OBS_02_PRODUCT_HAS_COUNTERS CACHE)
check_cxx_source_compiles(
  "namespace sched_flow::perf_obs02 { void disable() noexcept; }\nint main() { sched_flow::perf_obs02::disable(); }"
  PERF_OBS_02_PRODUCT_HAS_COUNTERS
)
unset(CMAKE_REQUIRED_LIBRARIES)

if((PERF_OBS_02_RUNTIME_COUNTERS AND NOT PERF_OBS_02_PRODUCT_HAS_COUNTERS) OR (NOT PERF_OBS_02_RUNTIME_COUNTERS AND PERF_OBS_02_PRODUCT_HAS_COUNTERS))
  message(
    FATAL_ERROR "Fixture counter option does not match the linked product"
  )
endif()

add_executable(perf-obs-02 affine.cpp)

if(PERF_OBS_02_RUNTIME_COUNTERS)
  target_compile_definitions(perf-obs-02 PRIVATE PERF_OBS_02_RUNTIME_COUNTERS)
endif()
target_link_libraries(perf-obs-02 PRIVATE flow::runtime)
target_compile_features(perf-obs-02 PRIVATE cxx_std_23)
set_target_properties(
  perf-obs-02
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(perf-obs-02 PRIVATE -Wall -Wextra -Wpedantic)

include(CTest)

if(BUILD_TESTING)
  find_package(nlohmann_json 3.12 CONFIG REQUIRED)
  find_path(
    BOOST_UT_INCLUDE_DIR boost/ut.hpp
    HINTS "${FLOW_UT_INCLUDE}"
    REQUIRED
  )

  add_executable(perf-obs-02-package-identity-test package_identity_test.cpp)
  target_compile_features(perf-obs-02-package-identity-test PRIVATE cxx_std_23)
  set_target_properties(
    perf-obs-02-package-identity-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_include_directories(
    perf-obs-02-package-identity-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_link_libraries(
    perf-obs-02-package-identity-test
    PRIVATE nlohmann_json::nlohmann_json
  )
  target_compile_options(
    perf-obs-02-package-identity-test
    PRIVATE -Wall -Wextra -Wpedantic
  )
  add_test(
    NAME perf-obs-02.package-identity
    COMMAND
    perf-obs-02-package-identity-test
    "${flow_TOOLCHAIN_MANIFEST}"
    "$<BOOL:${PERF_OBS_02_RUNTIME_COUNTERS}>"
  )
  set_tests_properties(
    perf-obs-02.package-identity
    PROPERTIES
    LABELS unit
    TIMEOUT
    20
  )

  add_executable(perf-obs-02-notify-test notify_test.cpp)
  target_include_directories(
    perf-obs-02-notify-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_link_libraries(perf-obs-02-notify-test PRIVATE flow::runtime)
  target_compile_features(perf-obs-02-notify-test PRIVATE cxx_std_23)
  target_compile_definitions(
    perf-obs-02-notify-test
    PRIVATE
    PERF_OBS_02_TEST_NOTIFY_HOOK
  )
  set_target_properties(
    perf-obs-02-notify-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    perf-obs-02-notify-test
    PRIVATE -Wall -Wextra -Wpedantic
  )
  add_test(NAME perf-obs-02.notify-lifetime COMMAND perf-obs-02-notify-test)
  set_tests_properties(
    perf-obs-02.notify-lifetime
    PROPERTIES
    LABELS unit
    TIMEOUT
    20
  )

  add_executable(perf-obs-02-actual-work-test actual_work_test.cpp)
  target_include_directories(
    perf-obs-02-actual-work-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_compile_features(perf-obs-02-actual-work-test PRIVATE cxx_std_23)
  set_target_properties(
    perf-obs-02-actual-work-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    perf-obs-02-actual-work-test
    PRIVATE -Wall -Wextra -Wpedantic
  )
  add_test(
    NAME perf-obs-02.actual-work-receipt
    COMMAND perf-obs-02-actual-work-test
  )
  set_tests_properties(
    perf-obs-02.actual-work-receipt
    PROPERTIES
    LABELS unit
    TIMEOUT
    20
  )

  add_executable(perf-obs-02-verification-test verification_test.cpp)
  target_include_directories(
    perf-obs-02-verification-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_compile_features(perf-obs-02-verification-test PRIVATE cxx_std_23)
  set_target_properties(
    perf-obs-02-verification-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    perf-obs-02-verification-test
    PRIVATE -Wall -Wextra -Wpedantic
  )
  add_test(
    NAME perf-obs-02.buffer-verification
    COMMAND perf-obs-02-verification-test
  )
  set_tests_properties(
    perf-obs-02.buffer-verification
    PROPERTIES
    LABELS unit
    TIMEOUT
    20
  )

  add_executable(perf-obs-02-placement-test placement_test.cpp)
  target_include_directories(
    perf-obs-02-placement-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_compile_features(perf-obs-02-placement-test PRIVATE cxx_std_23)
  set_target_properties(
    perf-obs-02-placement-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    perf-obs-02-placement-test
    PRIVATE -Wall -Wextra -Wpedantic
  )
  add_test(NAME perf-obs-02.placement COMMAND perf-obs-02-placement-test)
  set_tests_properties(perf-obs-02.placement PROPERTIES LABELS unit TIMEOUT 20)

  add_executable(perf-obs-02-overlap-test overlap_test.cpp)
  target_include_directories(
    perf-obs-02-overlap-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_compile_features(perf-obs-02-overlap-test PRIVATE cxx_std_23)
  set_target_properties(
    perf-obs-02-overlap-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    perf-obs-02-overlap-test
    PRIVATE -Wall -Wextra -Wpedantic
  )
  add_test(NAME perf-obs-02.overlap COMMAND perf-obs-02-overlap-test)
  set_tests_properties(perf-obs-02.overlap PROPERTIES LABELS unit TIMEOUT 20)

  add_executable(perf-obs-02-validity-test validity_test.cpp)
  target_include_directories(
    perf-obs-02-validity-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_compile_features(perf-obs-02-validity-test PRIVATE cxx_std_23)
  set_target_properties(
    perf-obs-02-validity-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    perf-obs-02-validity-test
    PRIVATE -Wall -Wextra -Wpedantic
  )
  add_test(NAME perf-obs-02.validity COMMAND perf-obs-02-validity-test)
  set_tests_properties(perf-obs-02.validity PROPERTIES LABELS unit TIMEOUT 20)

  add_executable(perf-obs-02-measurement-test measurement_test.cpp)
  target_include_directories(
    perf-obs-02-measurement-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_compile_features(perf-obs-02-measurement-test PRIVATE cxx_std_23)
  set_target_properties(
    perf-obs-02-measurement-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    perf-obs-02-measurement-test
    PRIVATE -Wall -Wextra -Wpedantic
  )
  add_test(NAME perf-obs-02.drain-timing COMMAND perf-obs-02-measurement-test)
  set_tests_properties(
    perf-obs-02.drain-timing
    PROPERTIES
    LABELS unit
    TIMEOUT
    20
  )

  add_executable(perf-obs-02-retry-test retry_test.cpp)
  target_include_directories(
    perf-obs-02-retry-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_link_libraries(perf-obs-02-retry-test PRIVATE flow::runtime)
  target_compile_features(perf-obs-02-retry-test PRIVATE cxx_std_23)
  set_target_properties(
    perf-obs-02-retry-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    perf-obs-02-retry-test
    PRIVATE -Wall -Wextra -Wpedantic
  )
  add_test(NAME perf-obs-02.retry-accounting COMMAND perf-obs-02-retry-test)
  set_tests_properties(
    perf-obs-02.retry-accounting
    PROPERTIES
    LABELS unit
    TIMEOUT
    20
  )

  add_executable(perf-obs-02-zero-test zero_test.cpp)
  target_include_directories(
    perf-obs-02-zero-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_link_libraries(perf-obs-02-zero-test PRIVATE flow::runtime)
  target_compile_features(perf-obs-02-zero-test PRIVATE cxx_std_23)
  set_target_properties(
    perf-obs-02-zero-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(perf-obs-02-zero-test PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME perf-obs-02.zero-dispatch COMMAND perf-obs-02-zero-test)
  set_tests_properties(
    perf-obs-02.zero-dispatch
    PROPERTIES
    LABELS integration
    TIMEOUT
    20
  )

  find_package(Threads REQUIRED)

  add_library(
    perf-obs-02-fixture
    STATIC affine_fixture.cpp ../support/profiling/child_process.cpp
  )
  target_compile_features(perf-obs-02-fixture PRIVATE cxx_std_23)
  set_target_properties(
    perf-obs-02-fixture
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_include_directories(perf-obs-02-fixture PRIVATE ../support/profiling)
  target_link_libraries(
    perf-obs-02-fixture
    PRIVATE nlohmann_json::nlohmann_json Threads::Threads
  )
  target_compile_options(perf-obs-02-fixture PRIVATE -Wall -Wextra -Wpedantic)

  add_executable(perf-obs-02-affine-test affine_test.cpp)
  target_compile_features(perf-obs-02-affine-test PRIVATE cxx_std_23)
  set_target_properties(
    perf-obs-02-affine-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_include_directories(
    perf-obs-02-affine-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_link_libraries(
    perf-obs-02-affine-test
    PRIVATE perf-obs-02-fixture nlohmann_json::nlohmann_json
  )
  target_compile_options(
    perf-obs-02-affine-test
    PRIVATE -Wall -Wextra -Wpedantic
  )
  add_test(
    NAME perf-obs-02.matched-routes
    COMMAND
    "${CMAKE_COMMAND}"
    -E
    env
    "PERF_OBS_02_BINARY=$<TARGET_FILE:perf-obs-02>"
    "PERF_OBS_02_RUNTIME_COUNTERS=$<BOOL:${PERF_OBS_02_RUNTIME_COUNTERS}>"
    "$<TARGET_FILE:perf-obs-02-affine-test>"
  )
  set_tests_properties(
    perf-obs-02.matched-routes
    PROPERTIES
    LABELS integration
    TIMEOUT
    60
  )

  if(PERF_OBS_02_RUNTIME_COUNTERS)
    add_executable(perf-obs-02-runtime-counters-test runtime_counters_test.cpp)
    target_include_directories(
      perf-obs-02-runtime-counters-test
      SYSTEM
      PRIVATE "${BOOST_UT_INCLUDE_DIR}"
    )
    target_link_libraries(
      perf-obs-02-runtime-counters-test
      PRIVATE perf-obs-02-fixture nlohmann_json::nlohmann_json
    )
    target_compile_features(
      perf-obs-02-runtime-counters-test
      PRIVATE cxx_std_23
    )
    set_target_properties(
      perf-obs-02-runtime-counters-test
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
      COMPILE_WARNING_AS_ERROR
      ON
    )
    target_compile_options(
      perf-obs-02-runtime-counters-test
      PRIVATE -Wall -Wextra -Wpedantic
    )
    add_test(
      NAME perf-obs-02.runtime-counters
      COMMAND perf-obs-02-runtime-counters-test "$<TARGET_FILE:perf-obs-02>"
    )
    set_tests_properties(
      perf-obs-02.runtime-counters
      PROPERTIES
      LABELS integration
      TIMEOUT
      60
    )

    add_executable(perf-obs-02-overflow-test overflow_test.cpp)
    target_include_directories(
      perf-obs-02-overflow-test
      SYSTEM
      PRIVATE "${BOOST_UT_INCLUDE_DIR}"
    )
    target_link_libraries(perf-obs-02-overflow-test PRIVATE flow::runtime)
    target_compile_features(perf-obs-02-overflow-test PRIVATE cxx_std_23)
    set_target_properties(
      perf-obs-02-overflow-test
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
      COMPILE_WARNING_AS_ERROR
      ON
    )
    target_compile_options(
      perf-obs-02-overflow-test
      PRIVATE -Wall -Wextra -Wpedantic
    )
    add_test(
      NAME perf-obs-02.counter-overflow
      COMMAND perf-obs-02-overflow-test
    )
    set_tests_properties(
      perf-obs-02.counter-overflow
      PROPERTIES
      LABELS unit
      TIMEOUT
      20
    )

    add_executable(perf-obs-02-streaming-test streaming_test.cpp)
    target_include_directories(
      perf-obs-02-streaming-test
      SYSTEM
      PRIVATE "${BOOST_UT_INCLUDE_DIR}"
    )
    target_link_libraries(perf-obs-02-streaming-test PRIVATE flow::runtime)
    target_compile_features(perf-obs-02-streaming-test PRIVATE cxx_std_23)
    set_target_properties(
      perf-obs-02-streaming-test
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
      COMPILE_WARNING_AS_ERROR
      ON
    )
    target_compile_options(
      perf-obs-02-streaming-test
      PRIVATE -Wall -Wextra -Wpedantic
    )
    add_test(
      NAME perf-obs-02.streaming-alignment
      COMMAND perf-obs-02-streaming-test
    )
    set_tests_properties(
      perf-obs-02.streaming-alignment
      PROPERTIES
      LABELS integration
      TIMEOUT
      20
    )

    add_executable(perf-obs-02-observer-test observer_test.cpp)
    target_include_directories(
      perf-obs-02-observer-test
      SYSTEM
      PRIVATE "${BOOST_UT_INCLUDE_DIR}"
    )
    target_link_libraries(perf-obs-02-observer-test PRIVATE flow::runtime)
    target_compile_features(perf-obs-02-observer-test PRIVATE cxx_std_23)
    target_include_directories(
      perf-obs-02-observer-test
      PRIVATE ../../src/cpu/workers ../../src/cpu/admission ../../src/control
    )
    target_compile_definitions(
      perf-obs-02-observer-test
      PRIVATE
      PERF_OBS_02_RUNTIME_COUNTERS
    )
    set_target_properties(
      perf-obs-02-observer-test
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
      COMPILE_WARNING_AS_ERROR
      ON
    )
    target_compile_options(
      perf-obs-02-observer-test
      PRIVATE -Wall -Wextra -Wpedantic
    )
    add_test(
      NAME perf-obs-02.existing-observer
      COMMAND perf-obs-02-observer-test
    )
    set_tests_properties(
      perf-obs-02.existing-observer
      PROPERTIES
      LABELS unit
      TIMEOUT
      20
    )

    add_executable(perf-obs-02-wakeup-counter-test wakeup_counter_test.cpp)
    target_include_directories(
      perf-obs-02-wakeup-counter-test
      SYSTEM
      PRIVATE "${BOOST_UT_INCLUDE_DIR}"
    )
    target_link_libraries(perf-obs-02-wakeup-counter-test PRIVATE flow::runtime)
    target_compile_features(perf-obs-02-wakeup-counter-test PRIVATE cxx_std_23)
    target_include_directories(
      perf-obs-02-wakeup-counter-test
      PRIVATE ../../src/cpu/workers ../../src/cpu/admission ../../src/control
    )
    set_target_properties(
      perf-obs-02-wakeup-counter-test
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
      COMPILE_WARNING_AS_ERROR
      ON
    )
    target_compile_options(
      perf-obs-02-wakeup-counter-test
      PRIVATE -Wall -Wextra -Wpedantic
    )
    add_test(
      NAME perf-obs-02.wakeup-notification-counter
      COMMAND perf-obs-02-wakeup-counter-test
    )
    set_tests_properties(
      perf-obs-02.wakeup-notification-counter
      PROPERTIES
      LABELS unit
      TIMEOUT
      20
    )
  endif()
endif()
