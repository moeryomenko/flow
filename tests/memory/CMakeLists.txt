find_package(Threads REQUIRED)
find_path(BOOST_UT_INCLUDE_DIR boost/ut.hpp HINTS "${FLOW_UT_INCLUDE}" REQUIRED)

add_executable(flow-memory-test account.cpp)
target_include_directories(
  flow-memory-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
target_link_libraries(flow-memory-test PRIVATE flow::memory Threads::Threads)
set_target_properties(
  flow-memory-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-memory-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)
add_test(NAME flow.memory COMMAND flow-memory-test)
set_tests_properties(
  flow.memory
  PROPERTIES
  LABELS "unit;integration"
  TIMEOUT
  20
)

add_executable(flow-arena-test arena.cpp)
target_include_directories(
  flow-arena-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
target_link_libraries(flow-arena-test PRIVATE flow::memory Threads::Threads)
set_target_properties(
  flow-arena-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-arena-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)
add_test(NAME flow.arena COMMAND flow-arena-test)
set_tests_properties(flow.arena PROPERTIES LABELS "unit;integration" TIMEOUT 20)

get_property(consumer_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
add_test(
  NAME flow.memory-installed-consumer
  COMMAND
  "${CMAKE_COMMAND}"
  -Devidence_suite=memory
  "-Devidence_runner=$<TARGET_FILE:flow-ctest-evidence>"
  "-Dproducer_build=${PROJECT_BINARY_DIR}"
  "-Dproducer_libdir=${CMAKE_INSTALL_LIBDIR}"
  "-Dconsumer_source=${CMAKE_CURRENT_SOURCE_DIR}/consumer"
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
  flow.memory-installed-consumer
  PROPERTIES
  LABELS consumer
  TIMEOUT
  180
)

add_executable(flow-resource-test resource.cpp)
target_include_directories(
  flow-resource-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
target_link_libraries(flow-resource-test PRIVATE flow::memory)
set_target_properties(
  flow-resource-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)
add_test(NAME flow.memory-resource COMMAND flow-resource-test)
set_tests_properties(flow.memory-resource PROPERTIES LABELS unit TIMEOUT 20)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_compile_definitions(
    flow-resource-test
    PRIVATE
    SCHED_FLOW_TEST_LINUX_VM
  )
  add_executable(flow-extent-test extent.cpp)
  target_include_directories(
    flow-extent-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_link_libraries(flow-extent-test PRIVATE flow::memory)
  set_target_properties(
    flow-extent-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    flow-extent-test
    PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
  )
  add_test(NAME flow.extent COMMAND flow-extent-test)
  set_tests_properties(flow.extent PROPERTIES LABELS unit TIMEOUT 20)

  add_executable(flow-linux-vm-test virtual_memory.cpp)
  target_link_libraries(flow-linux-vm-test PRIVATE flow::memory)
  target_include_directories(
    flow-linux-vm-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  set_target_properties(
    flow-linux-vm-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    flow-linux-vm-test
    PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
  )
  add_test(NAME flow.linux-vm COMMAND flow-linux-vm-test)
  set_tests_properties(flow.linux-vm PROPERTIES LABELS unit TIMEOUT 20)
endif()

add_executable(flow-slab-test slab.cpp)
target_include_directories(
  flow-slab-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
target_compile_features(flow-slab-test PRIVATE cxx_std_23)
target_link_libraries(flow-slab-test PRIVATE Threads::Threads)
set_target_properties(
  flow-slab-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-slab-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)
add_test(NAME flow.slab COMMAND flow-slab-test)
set_tests_properties(flow.slab PROPERTIES LABELS unit TIMEOUT 20)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(flow-worker-heap-test worker_heap.cpp)
  target_include_directories(
    flow-worker-heap-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_link_libraries(
    flow-worker-heap-test
    PRIVATE flow::memory Threads::Threads
  )
  set_target_properties(
    flow-worker-heap-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    flow-worker-heap-test
    PRIVATE "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  )
  add_test(NAME flow.worker-heap COMMAND flow-worker-heap-test)
  set_tests_properties(flow.worker-heap PROPERTIES LABELS unit TIMEOUT 20)

  add_executable(flow-owner-free-lifetime-test owner_free_lifetime.cpp)
  target_include_directories(
    flow-owner-free-lifetime-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_link_libraries(
    flow-owner-free-lifetime-test
    PRIVATE flow::memory Threads::Threads
  )
  set_target_properties(
    flow-owner-free-lifetime-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    flow-owner-free-lifetime-test
    PRIVATE -Wall -Wextra -Wpedantic
  )
  target_link_options(
    flow-owner-free-lifetime-test
    PRIVATE LINKER:--wrap=pthread_mutex_lock
  )
  if(SCHED_FLOW_STANDARD_LIBRARY MATCHES "libc[+][+]")
    target_link_options(
      flow-owner-free-lifetime-test
      PRIVATE LINKER:--wrap=_ZNSt3__15mutex4lockEv
    )
  endif()
  add_test(NAME flow.owner-free-lifetime COMMAND flow-owner-free-lifetime-test)
  set_tests_properties(
    flow.owner-free-lifetime
    PROPERTIES
    LABELS unit
    TIMEOUT
    20
  )
endif()

add_executable(flow-region-test region.cpp)
target_link_libraries(flow-region-test PRIVATE flow::memory)
target_include_directories(
  flow-region-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
set_target_properties(
  flow-region-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)
add_test(NAME flow.region COMMAND flow-region-test)
set_tests_properties(flow.region PROPERTIES LABELS unit TIMEOUT 20)

add_executable(flow-vector-test vector.cpp)
target_link_libraries(flow-vector-test PRIVATE flow::memory)
target_include_directories(
  flow-vector-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
set_target_properties(
  flow-vector-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)
add_test(NAME flow.vector COMMAND flow-vector-test)
set_tests_properties(flow.vector PROPERTIES LABELS unit TIMEOUT 20)

add_executable(flow-object-pool-test object_pool.cpp)
target_link_libraries(flow-object-pool-test PRIVATE flow::memory)
target_include_directories(
  flow-object-pool-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
set_target_properties(
  flow-object-pool-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)
add_test(NAME flow.object-pool COMMAND flow-object-pool-test)
set_tests_properties(flow.object-pool PROPERTIES LABELS unit TIMEOUT 20)

add_executable(flow-worker-resource-test worker_resource.cpp)
target_include_directories(
  flow-worker-resource-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
target_link_libraries(
  flow-worker-resource-test
  PRIVATE flow::memory Threads::Threads
)
set_target_properties(
  flow-worker-resource-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)
add_test(NAME flow.worker-resource COMMAND flow-worker-resource-test)
set_tests_properties(
  flow.worker-resource
  PROPERTIES
  LABELS "unit;integration"
  TIMEOUT
  20
)

add_executable(flow-memory-execution-test execution.cpp)
target_include_directories(
  flow-memory-execution-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
target_link_libraries(
  flow-memory-execution-test
  PRIVATE flow::memory flow::extensions flow::hosted
)
set_target_properties(
  flow-memory-execution-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)
add_test(NAME flow.memory-execution COMMAND flow-memory-execution-test)
set_tests_properties(
  flow.memory-execution
  PROPERTIES
  LABELS "unit;integration"
  TIMEOUT
  20
)

add_executable(flow-capacity-controller-test capacity_controller.cpp)
target_include_directories(
  flow-capacity-controller-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
target_link_libraries(flow-capacity-controller-test PRIVATE flow::memory)
set_target_properties(
  flow-capacity-controller-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(
  flow-capacity-controller-test
  PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
)
add_test(NAME flow.capacity-controller COMMAND flow-capacity-controller-test)
set_tests_properties(flow.capacity-controller PROPERTIES LABELS unit TIMEOUT 20)

add_executable(flow-cache-budget-test cache_budget.cpp)
target_link_libraries(flow-cache-budget-test PRIVATE flow::memory)
target_include_directories(
  flow-cache-budget-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
set_target_properties(
  flow-cache-budget-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)
add_test(NAME flow.cache-budget COMMAND flow-cache-budget-test)
set_tests_properties(flow.cache-budget PROPERTIES LABELS unit TIMEOUT 20)

add_executable(flow-credit-ledger-test credit_ledger.cpp)
target_link_libraries(flow-credit-ledger-test PRIVATE flow::memory)
target_include_directories(
  flow-credit-ledger-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
set_target_properties(
  flow-credit-ledger-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)
add_test(NAME flow.credit-ledger COMMAND flow-credit-ledger-test)
set_tests_properties(flow.credit-ledger PROPERTIES LABELS unit TIMEOUT 20)

add_executable(flow-adaptive-epoch-test adaptive_epoch.cpp)
target_include_directories(
  flow-adaptive-epoch-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
target_link_libraries(
  flow-adaptive-epoch-test
  PRIVATE flow::memory flow::hosted
)
set_target_properties(
  flow-adaptive-epoch-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)
add_test(NAME flow.adaptive-epoch COMMAND flow-adaptive-epoch-test)
set_tests_properties(flow.adaptive-epoch PROPERTIES LABELS unit TIMEOUT 20)
