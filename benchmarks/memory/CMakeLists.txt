cmake_minimum_required(VERSION 4.4)
project(FlowMemoryBaseline LANGUAGES CXX)

add_executable(flow-memory baseline.cpp)
target_compile_features(flow-memory PRIVATE cxx_std_23)
set_target_properties(
  flow-memory
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)

include(../adapter-identity.cmake)
sched_flow_bench_identity(flow-memory)

include(CTest)

option(
  SCHED_FLOW_MEMORY_SCHEDULER_BENCH "Build installed-package scheduler fixture"
  OFF
)

if(SCHED_FLOW_MEMORY_SCHEDULER_BENCH)
  find_package(flow CONFIG REQUIRED)

  add_executable(flow-memory-scheduler scheduler.cpp)
  target_link_libraries(flow-memory-scheduler PRIVATE flow::hosted flow::memory)
  target_compile_features(flow-memory-scheduler PRIVATE cxx_std_23)
  set_target_properties(
    flow-memory-scheduler
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
  )

  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Threads REQUIRED)

    add_executable(flow-memory-capacity capacity.cpp)
    target_link_libraries(
      flow-memory-capacity
      PRIVATE flow::memory Threads::Threads
    )
    target_compile_features(flow-memory-capacity PRIVATE cxx_std_23)
    set_target_properties(
      flow-memory-capacity
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
    )
    target_compile_options(
      flow-memory-capacity
      PRIVATE -Wall -Wextra -Wpedantic
    )

    add_executable(flow-memory-remote-free remote_free.cpp)
    target_link_libraries(
      flow-memory-remote-free
      PRIVATE flow::memory Threads::Threads
    )
    target_compile_features(flow-memory-remote-free PRIVATE cxx_std_23)
    set_target_properties(
      flow-memory-remote-free
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
    )
    target_compile_options(
      flow-memory-remote-free
      PRIVATE -Wall -Wextra -Wpedantic
    )

    if(BUILD_TESTING)
      find_path(
        flow_memory_ut_include boost/ut.hpp
        HINTS "${FLOW_UT_INCLUDE}"
        REQUIRED
      )

      find_package(nlohmann_json 3.12 CONFIG REQUIRED)

      add_executable(
        flow-memory-scheduler-test
        scheduler-test.cpp
        ../support/profiling/child_process.cpp
      )
      target_compile_features(flow-memory-scheduler-test PRIVATE cxx_std_23)
      target_include_directories(
        flow-memory-scheduler-test
        PRIVATE ../support/profiling
      )
      target_include_directories(
        flow-memory-scheduler-test
        SYSTEM
        PRIVATE "${flow_memory_ut_include}"
      )
      target_link_libraries(
        flow-memory-scheduler-test
        PRIVATE Threads::Threads nlohmann_json::nlohmann_json
      )
      set_target_properties(
        flow-memory-scheduler-test
        PROPERTIES
        CXX_EXTENSIONS
        OFF
        CXX_SCAN_FOR_MODULES
        OFF
      )
      add_test(
        NAME flow.memory.scheduler-open
        COMMAND
        flow-memory-scheduler-test
        "$<TARGET_FILE:flow-memory-scheduler>"
      )
      set_tests_properties(
        flow.memory.scheduler-open
        PROPERTIES
        LABELS integration
        TIMEOUT
        120
      )
    endif()
  endif()
endif()

option(
  SCHED_FLOW_MEMORY_PRESSURE_BENCH "Build installed-package pressure fixture"
  OFF
)

if(SCHED_FLOW_MEMORY_PRESSURE_BENCH)
  find_package(flow CONFIG REQUIRED)

  find_package(Threads REQUIRED)

  add_executable(flow-memory-pressure pressure.cpp)
  target_link_libraries(
    flow-memory-pressure
    PRIVATE flow::memory Threads::Threads
  )
  target_compile_features(flow-memory-pressure PRIVATE cxx_std_23)
  set_target_properties(
    flow-memory-pressure
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
  )
endif()

option(
  SCHED_FLOW_MEMORY_CREDIT_DIAGNOSTIC
  "Build the private capacity-controller replay"
  OFF
)

if(SCHED_FLOW_MEMORY_CREDIT_DIAGNOSTIC)
  find_package(Threads REQUIRED)

  add_executable(
    flow-memory-credit-diagnostic
    capacity_credit.cpp
    ../../src/memory/adaptive_epoch.cpp
    ../../src/memory/capacity_controller.cpp
    ../../src/memory/credit_ledger.cpp
  )
  target_link_libraries(flow-memory-credit-diagnostic PRIVATE Threads::Threads)
  target_compile_features(flow-memory-credit-diagnostic PRIVATE cxx_std_23)
  set_target_properties(
    flow-memory-credit-diagnostic
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
  )

  if(BUILD_TESTING)
    add_test(
      NAME memory-credit-diagnostic
      COMMAND flow-memory-credit-diagnostic
    )
    set_tests_properties(
      memory-credit-diagnostic
      PROPERTIES
      LABELS unit
      TIMEOUT
      10
    )
  endif()
endif()

option(
  SCHED_FLOW_MEMORY_ALLOCATOR_REFERENCE "Build matched allocator workloads"
  OFF
)
set(
  SCHED_FLOW_JEMALLOC_REFERENCE_VERSION ""
  CACHE
  STRING "Exact installed jemalloc version"
)
set(
  SCHED_FLOW_TCMALLOC_REFERENCE_VERSION ""
  CACHE
  STRING "Exact installed gperftools version"
)

if(SCHED_FLOW_MEMORY_ALLOCATOR_REFERENCE AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  find_package(flow CONFIG REQUIRED)

  find_package(Threads REQUIRED)

  function(sched_flow_allocator_reference name version)
    add_executable(flow-allocator-${name} allocator_reference.cpp)
    target_compile_features(flow-allocator-${name} PRIVATE cxx_std_23)
    target_compile_definitions(
      flow-allocator-${name}
      PRIVATE SCHED_FLOW_REFERENCE_VERSION="${version}"
    )
    target_compile_options(
      flow-allocator-${name}
      PRIVATE -Wall -Wextra -Wpedantic
    )
    target_link_libraries(flow-allocator-${name} PRIVATE Threads::Threads)
    set_target_properties(
      flow-allocator-${name}
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
      COMPILE_WARNING_AS_ERROR
      ON
    )
  endfunction()

  sched_flow_allocator_reference(flow installed-package)
  target_link_libraries(flow-allocator-flow PRIVATE flow::memory)

  if(SCHED_FLOW_JEMALLOC_REFERENCE_VERSION)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(
      Jemalloc
      REQUIRED
      IMPORTED_TARGET "jemalloc=${SCHED_FLOW_JEMALLOC_REFERENCE_VERSION}"
    )
    sched_flow_allocator_reference(jemalloc "${Jemalloc_VERSION}")
    target_compile_definitions(
      flow-allocator-jemalloc
      PRIVATE
      SCHED_FLOW_COMPARE_JEMALLOC
    )
    target_link_libraries(
      flow-allocator-jemalloc
      PRIVATE PkgConfig::Jemalloc ${CMAKE_DL_LIBS}
    )
  endif()

  if(SCHED_FLOW_TCMALLOC_REFERENCE_VERSION)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(
      TCMalloc
      REQUIRED
      IMPORTED_TARGET "libtcmalloc=${SCHED_FLOW_TCMALLOC_REFERENCE_VERSION}"
    )
    sched_flow_allocator_reference(tcmalloc "${TCMalloc_VERSION}")
    target_compile_definitions(
      flow-allocator-tcmalloc
      PRIVATE
      SCHED_FLOW_COMPARE_TCMALLOC
    )
    target_link_libraries(
      flow-allocator-tcmalloc
      PRIVATE PkgConfig::TCMalloc ${CMAKE_DL_LIBS}
    )
  endif()
endif()
