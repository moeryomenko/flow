add_executable(flow-net-test sockets.cpp)
target_link_libraries(flow-net-test PRIVATE flow-linux-net)
target_include_directories(
  flow-net-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
target_link_options(
  flow-net-test
  PRIVATE
  "LINKER:--wrap=getsockname"
  "LINKER:--wrap=close"
  "LINKER:--wrap=io_uring_submit"
  "LINKER:--wrap=io_uring_peek_batch_cqe"
)
if(TARGET flow::linux_uring)
  get_target_property(
    net_zcrx_interface flow-linux-uring
    SCHED_FLOW_URING_HAS_ZCRX
  )
  if(net_zcrx_interface)
    add_executable(flow-net-hardware-receive-test hardware_receive.cpp)
    target_link_libraries(
      flow-net-hardware-receive-test
      PRIVATE flow::linux_uring PkgConfig::FlowLiburing
    )
    target_include_directories(
      flow-net-hardware-receive-test
      SYSTEM
      PRIVATE "${BOOST_UT_INCLUDE_DIR}"
    )
    set_target_properties(
      flow-net-hardware-receive-test
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
      COMPILE_WARNING_AS_ERROR
      ON
    )
    target_compile_options(
      flow-net-hardware-receive-test
      PRIVATE -Wall -Wextra -Wpedantic
    )
    foreach(
      call
      IN
      ITEMS
      uname
      getsockopt
      getpeername
      ioctl
      close
      munmap
      io_uring_queue_init_params
      io_uring_queue_exit
      io_uring_register_probe
      io_uring_register_ifq
      io_uring_submit
      io_uring_get_events
    )
      target_link_options(
        flow-net-hardware-receive-test
        PRIVATE "LINKER:--wrap=${call}"
      )
    endforeach()
    add_test(
      NAME flow.net-hardware-receive-model
      COMMAND flow-net-hardware-receive-test
    )
    set_tests_properties(
      flow.net-hardware-receive-model
      PROPERTIES
      LABELS unit
      TIMEOUT
      20
    )
  endif()
  add_executable(flow-net-direct-test direct_accept.cpp)
  target_include_directories(
    flow-net-direct-test
    PRIVATE "${PROJECT_SOURCE_DIR}/src/io/uring"
  )
  target_include_directories(
    flow-net-direct-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_link_libraries(
    flow-net-direct-test
    PRIVATE flow::linux_uring PkgConfig::FlowLiburing
  )
  set_target_properties(
    flow-net-direct-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(flow-net-direct-test PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME flow.net-direct-model COMMAND flow-net-direct-test)
  set_tests_properties(flow.net-direct-model PROPERTIES LABELS unit TIMEOUT 5)
  if(SCHED_FLOW_TEST_NAMED_URING)
    add_test(
      NAME flow.net-direct-named
      COMMAND
      flow-net-public-test
      direct
      "${uring_baseline_release}"
      "${uring_baseline_build}"
    )
    set_tests_properties(
      flow.net-direct-named
      PROPERTIES
      LABELS named-uring
      TIMEOUT
      20
    )
  endif()

  target_include_directories(
    flow-net-test
    PRIVATE "${PROJECT_SOURCE_DIR}/src/net" "${PROJECT_SOURCE_DIR}/src/io/uring"
  )
  target_link_libraries(
    flow-net-test
    PRIVATE PkgConfig::FlowLiburing flow-operation-control
  )
endif()
set_target_properties(
  flow-net-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(flow-net-test PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME flow.net-sockets COMMAND flow-net-test)
add_test(NAME flow.net-zero-copy-send COMMAND flow-net-test zero-copy)
set_tests_properties(
  flow.net-sockets flow.net-zero-copy-send
  PROPERTIES
  LABELS integration
  TIMEOUT
  20
)
set_tests_properties(flow.net-zero-copy-send PROPERTIES SKIP_RETURN_CODE 77)
if(SCHED_FLOW_TEST_NAMED_URING)
  add_test(
    NAME flow.net-bundle-cq-budget
    COMMAND
    flow-net-test
    bundle-cq-budget
    "${uring_baseline_release}"
    "${uring_baseline_build}"
  )
  set_tests_properties(
    flow.net-bundle-cq-budget
    PROPERTIES
    LABELS "integration;named-uring"
    TIMEOUT
    20
  )
endif()

add_executable(flow-net-public-test consumer/main.cpp)
target_link_libraries(flow-net-public-test PRIVATE flow-linux-net)
target_compile_definitions(
  flow-net-public-test
  PRIVATE
  SCHED_FLOW_TEST_BUNDLE_EVENTS
)
target_link_libraries(flow-net-public-test PRIVATE PkgConfig::FlowLiburing)
target_link_options(
  flow-net-public-test
  PRIVATE
  "LINKER:--wrap=io_uring_submit"
  "LINKER:--wrap=io_uring_peek_batch_cqe"
  "LINKER:--wrap=io_uring_free_buf_ring"
)
set_target_properties(
  flow-net-public-test
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(flow-net-public-test PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME flow.net-public COMMAND flow-net-public-test)
add_test(NAME flow.net-bundle COMMAND flow-net-public-test bundle)
set_tests_properties(flow.net-public PROPERTIES LABELS integration TIMEOUT 20)
foreach(profile IN ITEMS multishot incremental)
  add_test(
    NAME flow.net-public-${profile}
    COMMAND flow-net-public-test ${profile}
  )
  set_tests_properties(
    flow.net-public-${profile}
    PROPERTIES
    LABELS integration
    TIMEOUT
    20
    SKIP_RETURN_CODE
    77
  )
endforeach()
set_tests_properties(
  flow.net-bundle
  PROPERTIES
  LABELS integration
  TIMEOUT
  20
  SKIP_RETURN_CODE
  77
)

if(TARGET flow::linux_uring)
  add_executable(flow-net-receive-test receive_native.cpp)
  target_include_directories(
    flow-net-receive-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_include_directories(
    flow-net-receive-test
    PRIVATE
    "${PROJECT_SOURCE_DIR}/src/io/uring"
    "${PROJECT_BINARY_DIR}/tests/uring-fixture"
  )
  target_link_libraries(
    flow-net-receive-test
    PRIVATE flow::linux_uring PkgConfig::FlowLiburing
  )
  set_target_properties(
    flow-net-receive-test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(flow-net-receive-test PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME flow.net-receive-model COMMAND flow-net-receive-test model)
  set_tests_properties(flow.net-receive-model PROPERTIES LABELS unit TIMEOUT 5)
  foreach(profile IN ITEMS multishot incremental)
    add_test(
      NAME flow.net-receive-native-${profile}
      COMMAND flow-net-receive-test ${profile}
    )
    set_tests_properties(
      flow.net-receive-native-${profile}
      PROPERTIES
      LABELS integration
      TIMEOUT
      12
      SKIP_RETURN_CODE
      77
    )
  endforeach()

  get_property(
    net_consumer_multi_config
    GLOBAL
    PROPERTY
    GENERATOR_IS_MULTI_CONFIG
  )
  add_test(
    NAME flow.net-installed-consumer
    COMMAND
    "${CMAKE_COMMAND}"
    -Devidence_suite=net
    "-Devidence_runner=$<TARGET_FILE:flow-ctest-evidence>"
    "-Dproducer_build=${PROJECT_BINARY_DIR}"
    "-Dproducer_libdir=${CMAKE_INSTALL_LIBDIR}"
    "-Dconsumer_named_uring=${SCHED_FLOW_TEST_NAMED_URING}"
    -Dconsumer_verbose=ON
    -Dconsumer_parallel=2
    "-Dconsumer_source=${CMAKE_CURRENT_SOURCE_DIR}/consumer"
    "-Dtest_root=${CMAKE_CURRENT_BINARY_DIR}"
    "-Dgenerator=${CMAKE_GENERATOR}"
    "-Dgenerator_platform=${CMAKE_GENERATOR_PLATFORM}"
    "-Dgenerator_toolset=${CMAKE_GENERATOR_TOOLSET}"
    "-Dmulti_config=${net_consumer_multi_config}"
    "-Dcompiler=${CMAKE_CXX_COMPILER}"
    "-Dconfig=$<CONFIG>"
    "-Dctest=${CMAKE_CTEST_COMMAND}"
    -P
    "${CMAKE_CURRENT_SOURCE_DIR}/../installed-consumer.cmake"
  )
  set_tests_properties(
    flow.net-installed-consumer
    PROPERTIES
    LABELS consumer
    TIMEOUT
    180
  )
  if(SCHED_FLOW_TEST_NAMED_URING)
    set_property(
      TEST flow.net-installed-consumer
      APPEND
      PROPERTY
      LABELS named-uring
    )
  endif()
endif()
