cmake_minimum_required(VERSION 4.4)
project(FlowCpuWorkloads LANGUAGES CXX)

find_package(flow CONFIG REQUIRED COMPONENTS runtime)

find_package(Threads REQUIRED)

add_executable(flow-cpu-workloads replay.cpp)
target_link_libraries(flow-cpu-workloads PRIVATE flow::runtime)
target_compile_features(flow-cpu-workloads PRIVATE cxx_std_23)
set_target_properties(
  flow-cpu-workloads
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(flow-cpu-workloads PRIVATE -Wall -Wextra -Wpedantic)

if(DEFINED SCHED_FLOW_BENCH_BINDING)
  option(BUILD_TESTING "Build the CPU workload tests" OFF)
endif()

include(CTest)

if(BUILD_TESTING)
  find_path(
    BOOST_UT_INCLUDE_DIR boost/ut.hpp
    HINTS "${FLOW_UT_INCLUDE}"
    REQUIRED
  )
  file(SHA256 "${BOOST_UT_INCLUDE_DIR}/boost/ut.hpp" boost_ut_sha256)

  if(NOT boost_ut_sha256 STREQUAL "5be9e228ba9055917e5c98a042858ae624ca9285e985b8297bd3ac2e2e49967d")
    message(FATAL_ERROR "Boost.UT header does not match the pinned revision")
  endif()

  add_executable(flow-producer-clock-test producer_clock_test.cpp)
  target_include_directories(
    flow-producer-clock-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_compile_features(flow-producer-clock-test PRIVATE cxx_std_23)
  set_target_properties(
    flow-producer-clock-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
  )
  target_compile_options(
    flow-producer-clock-test
    PRIVATE -Wall -Wextra -Wpedantic -UNDEBUG
  )
  add_test(NAME producer-clock COMMAND flow-producer-clock-test)
endif()

add_executable(flow-producer-probe producer_probe.cpp)
target_link_libraries(
  flow-producer-probe
  PRIVATE flow::runtime Threads::Threads
)
target_compile_features(flow-producer-probe PRIVATE cxx_std_23)
set_target_properties(
  flow-producer-probe
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(flow-producer-probe PRIVATE -Wall -Wextra -Wpedantic)

add_executable(flow-lifecycle lifecycle.cpp)
target_link_libraries(flow-lifecycle PRIVATE flow::runtime)
target_include_directories(flow-lifecycle PRIVATE ../../src/runtime)
target_compile_features(flow-lifecycle PRIVATE cxx_std_23)
set_target_properties(
  flow-lifecycle
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(flow-lifecycle PRIVATE -Wall -Wextra -Wpedantic)

add_executable(flow-memory-hierarchy memory_hierarchy.cpp)
target_link_libraries(flow-memory-hierarchy PRIVATE Threads::Threads)
target_compile_features(flow-memory-hierarchy PRIVATE cxx_std_23)
set_target_properties(
  flow-memory-hierarchy
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(flow-memory-hierarchy PRIVATE -Wall -Wextra -Wpedantic)

add_executable(flow-queue-contention queue_contention.cpp)
target_link_libraries(
  flow-queue-contention
  PRIVATE flow::runtime Threads::Threads
)
target_compile_features(flow-queue-contention PRIVATE cxx_std_23)
set_target_properties(
  flow-queue-contention
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(flow-queue-contention PRIVATE -Wall -Wextra -Wpedantic)

add_executable(flow-scheduler-contention scheduler_contention.cpp)
target_link_libraries(
  flow-scheduler-contention
  PRIVATE flow::runtime Threads::Threads
)
target_compile_features(flow-scheduler-contention PRIVATE cxx_std_23)
set_target_properties(
  flow-scheduler-contention
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-scheduler-contention
  PRIVATE -Wall -Wextra -Wpedantic
)

include(../adapter-identity.cmake)
sched_flow_bench_identity(flow-cpu-workloads)

# The bound development fixture uses private source headers with the same
# installed runtime archives as the other adapters.
if(DEFINED SCHED_FLOW_BENCH_BINDING)
  add_executable(flow-smt-replay smt.cpp)
  target_link_libraries(flow-smt-replay PRIVATE flow::runtime)
  target_compile_features(flow-smt-replay PRIVATE cxx_std_23)
  target_include_directories(
    flow-smt-replay
    PRIVATE
    ../../src/runtime
    ../../src/cpu/admission
    ../../src/cpu/workers
    ../../src/cpu/kernels
    ../../src/io/uring
    ../../src/io/files
    ../../src/control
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
  sched_flow_bench_identity(flow-smt-replay)
endif()

add_executable(flow-integrated-dag integrated_dag.cpp)
target_link_libraries(
  flow-integrated-dag
  PRIVATE flow::runtime Threads::Threads
)
target_compile_features(flow-integrated-dag PRIVATE cxx_std_23)
set_target_properties(
  flow-integrated-dag
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(flow-integrated-dag PRIVATE -Wall -Wextra -Wpedantic)

set(
  SCHED_FLOW_TBB_REFERENCE_VERSION ""
  CACHE
  STRING "Exact installed oneTBB version"
)

if(SCHED_FLOW_TBB_REFERENCE_VERSION AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(
    OneTBB
    REQUIRED
    IMPORTED_TARGET "tbb=${SCHED_FLOW_TBB_REFERENCE_VERSION}"
  )

  foreach(reference IN ITEMS flow onetbb)
    add_executable(flow-scheduler-${reference} scheduler_reference.cpp)
    target_compile_features(flow-scheduler-${reference} PRIVATE cxx_std_23)
    target_compile_options(
      flow-scheduler-${reference}
      PRIVATE -Wall -Wextra -Wpedantic
    )
    target_link_libraries(flow-scheduler-${reference} PRIVATE Threads::Threads)
    set_target_properties(
      flow-scheduler-${reference}
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
      COMPILE_WARNING_AS_ERROR
      ON
    )
  endforeach()
  target_compile_definitions(
    flow-scheduler-flow
    PRIVATE SCHED_FLOW_REFERENCE_VERSION="installed-package"
  )
  target_link_libraries(flow-scheduler-flow PRIVATE flow::runtime)
  target_compile_definitions(
    flow-scheduler-onetbb
    PRIVATE
    SCHED_FLOW_COMPARE_TBB SCHED_FLOW_REFERENCE_VERSION="${OneTBB_VERSION}"
  )
  target_link_libraries(
    flow-scheduler-onetbb
    PRIVATE PkgConfig::OneTBB ${CMAKE_DL_LIBS}
  )
endif()

set(
  SCHED_FLOW_HIGHWAY_REFERENCE_VERSION ""
  CACHE
  STRING "Exact installed Highway version"
)

if(SCHED_FLOW_HIGHWAY_REFERENCE_VERSION AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(
    Highway
    REQUIRED
    IMPORTED_TARGET "libhwy=${SCHED_FLOW_HIGHWAY_REFERENCE_VERSION}"
  )

  foreach(reference IN ITEMS flow highway)
    add_executable(flow-vector-${reference} vector_reference.cpp)
    target_compile_features(flow-vector-${reference} PRIVATE cxx_std_23)
    target_compile_options(
      flow-vector-${reference}
      PRIVATE -Wall -Wextra -Wpedantic -ffp-contract=off
    )
    target_link_libraries(flow-vector-${reference} PRIVATE Threads::Threads)
    set_target_properties(
      flow-vector-${reference}
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
      COMPILE_WARNING_AS_ERROR
      ON
    )
  endforeach()
  target_compile_definitions(
    flow-vector-flow
    PRIVATE SCHED_FLOW_REFERENCE_VERSION="installed-package"
  )
  target_link_libraries(flow-vector-flow PRIVATE flow::runtime)
  target_sources(flow-vector-highway PRIVATE highway_affine.cpp)
  target_include_directories(
    flow-vector-highway
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
  )
  target_compile_definitions(
    flow-vector-highway
    PRIVATE
    SCHED_FLOW_COMPARE_HIGHWAY SCHED_FLOW_REFERENCE_VERSION="${Highway_VERSION}"
  )
  target_link_libraries(
    flow-vector-highway
    PRIVATE PkgConfig::Highway ${CMAKE_DL_LIBS}
  )
endif()
