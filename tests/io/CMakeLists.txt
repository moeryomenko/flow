add_executable(flow-io-test consumer/main.cpp)
target_link_libraries(flow-io-test PRIVATE flow::io)
add_test(NAME flow.io-values COMMAND flow-io-test)
set_tests_properties(flow.io-values PROPERTIES LABELS unit TIMEOUT 20)
set(io_test_targets flow-io-test)

find_package(Threads REQUIRED)
find_path(BOOST_UT_INCLUDE_DIR boost/ut.hpp HINTS "${FLOW_UT_INCLUDE}" REQUIRED)
add_executable(flow-uring-cycle-test uring_cycle.cpp)
target_link_libraries(flow-uring-cycle-test PRIVATE flow::core Threads::Threads)
target_include_directories(
  flow-uring-cycle-test
  PRIVATE "${PROJECT_SOURCE_DIR}/src/io/uring"
)
target_include_directories(
  flow-uring-cycle-test
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
add_test(NAME flow.uring-cycle COMMAND flow-uring-cycle-test)
set_tests_properties(flow.uring-cycle PROPERTIES LABELS unit TIMEOUT 20)
list(APPEND io_test_targets flow-uring-cycle-test)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(flow-native-endpoint-test native_endpoint.cpp)
  target_link_libraries(flow-native-endpoint-test PRIVATE flow::io)
  target_include_directories(
    flow-native-endpoint-test
    PRIVATE "${PROJECT_SOURCE_DIR}/src/io"
  )
  target_include_directories(
    flow-native-endpoint-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  add_test(NAME flow.native-endpoint COMMAND flow-native-endpoint-test)
  set_tests_properties(flow.native-endpoint PROPERTIES LABELS unit TIMEOUT 20)
  list(APPEND io_test_targets flow-native-endpoint-test)
endif()

if(TARGET flow-linux-uring)
  add_executable(flow-uring-bundle-test uring_bundle.cpp)
  target_link_libraries(flow-uring-bundle-test PRIVATE flow-linux-uring)
  target_include_directories(
    flow-uring-bundle-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  add_test(NAME flow.uring-bundle-model COMMAND flow-uring-bundle-test)
  set_tests_properties(
    flow.uring-bundle-model
    PROPERTIES
    LABELS unit
    TIMEOUT
    20
  )
  list(APPEND io_test_targets flow-uring-bundle-test)
  if(FLOW_TEST_NAMED_URING)
    add_executable(flow-uring-bundle-native-test uring_bundle_native.cpp)
    target_include_directories(
      flow-uring-bundle-native-test
      SYSTEM
      PRIVATE "${BOOST_UT_INCLUDE_DIR}"
    )
    target_include_directories(
      flow-uring-bundle-native-test
      PRIVATE
      "${PROJECT_SOURCE_DIR}/src/io/uring"
      "${PROJECT_BINARY_DIR}/tests/uring-fixture"
    )
    target_link_libraries(
      flow-uring-bundle-native-test
      PRIVATE flow-linux-uring PkgConfig::FlowLiburing flow-operation-control
    )
    add_test(
      NAME flow.uring-bundle-native
      COMMAND flow-uring-bundle-native-test
    )
    set_tests_properties(
      flow.uring-bundle-native
      PROPERTIES
      LABELS "integration;named-uring"
      TIMEOUT
      12
    )
    list(APPEND io_test_targets flow-uring-bundle-native-test)
  endif()
  add_executable(flow-uring-nic-support-test consumer/uring_nic.cpp)
  target_link_libraries(flow-uring-nic-support-test PRIVATE flow-linux-uring)
  get_target_property(zcrx_interface flow-linux-uring FLOW_URING_HAS_ZCRX)
  add_test(
    NAME flow.uring-nic-support
    COMMAND flow-uring-nic-support-test "$<IF:$<BOOL:${zcrx_interface}>,ON,OFF>"
  )
  set_tests_properties(flow.uring-nic-support PROPERTIES LABELS unit TIMEOUT 20)
  list(APPEND io_test_targets flow-uring-nic-support-test)
  if(zcrx_interface)
    add_executable(flow-uring-nic-model-test uring_nic.cpp)
    target_link_libraries(
      flow-uring-nic-model-test
      PRIVATE flow-linux-uring PkgConfig::FlowLiburing
    )
    target_include_directories(
      flow-uring-nic-model-test
      PRIVATE "${PROJECT_SOURCE_DIR}/src/io/uring"
    )
    target_include_directories(
      flow-uring-nic-model-test
      SYSTEM
      PRIVATE "${BOOST_UT_INCLUDE_DIR}"
    )
    target_link_options(
      flow-uring-nic-model-test
      PRIVATE "LINKER:--wrap=io_uring_register_ifq"
    )
    add_test(NAME flow.uring-nic-model COMMAND flow-uring-nic-model-test)
    set_tests_properties(flow.uring-nic-model PROPERTIES LABELS unit TIMEOUT 20)
    list(APPEND io_test_targets flow-uring-nic-model-test)
  endif()
  add_executable(flow-uring-send-test uring_send.cpp)
  target_link_libraries(flow-uring-send-test PRIVATE flow-linux-uring)
  target_include_directories(
    flow-uring-send-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  add_test(NAME flow.uring-send-model COMMAND flow-uring-send-test)
  set_tests_properties(flow.uring-send-model PROPERTIES LABELS unit TIMEOUT 20)
  list(APPEND io_test_targets flow-uring-send-test)
  add_executable(flow-uring-device-test uring_device.cpp)
  target_include_directories(
    flow-uring-device-test
    PRIVATE "${PROJECT_SOURCE_DIR}/src/io/uring"
  )
  target_link_libraries(flow-uring-device-test PRIVATE flow-linux-uring)
  target_include_directories(
    flow-uring-device-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  add_test(NAME flow.uring-device COMMAND flow-uring-device-test)
  set_tests_properties(flow.uring-device PROPERTIES LABELS unit TIMEOUT 20)
  list(APPEND io_test_targets flow-uring-device-test)
  if(FLOW_LIBURING_VERSION STREQUAL uring_baseline_liburing)
    # Built here; run only inside the private guest with its disposable disk.
    add_executable(flow-uring-device-guest iopoll-vm/device.cpp)
    target_include_directories(
      flow-uring-device-guest
      PRIVATE
      "${PROJECT_SOURCE_DIR}/src/io/uring"
      "${PROJECT_BINARY_DIR}/tests/uring-device-fixture"
    )
    target_link_libraries(
      flow-uring-device-guest
      PRIVATE
      flow-linux-uring
      PkgConfig::FlowLiburing
      flow-operation-control
      Threads::Threads
    )
    target_link_options(
      flow-uring-device-guest
      PRIVATE
      "LINKER:--wrap=io_uring_submit"
      "LINKER:--wrap=io_uring_peek_batch_cqe"
    )
    list(APPEND io_test_targets flow-uring-device-guest)
  endif()

  add_executable(flow-uring-hybrid-test uring_hybrid.cpp)
  target_compile_features(flow-uring-hybrid-test PRIVATE cxx_std_23)
  target_include_directories(
    flow-uring-hybrid-test SYSTEM PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_link_libraries(flow-uring-hybrid-test PRIVATE Threads::Threads)
  add_test(NAME flow.uring-hybrid COMMAND flow-uring-hybrid-test)
  set_tests_properties(flow.uring-hybrid PROPERTIES LABELS unit TIMEOUT 60)
  list(APPEND io_test_targets flow-uring-hybrid-test)

  add_executable(flow-uring-retirement-test uring_retirement.cpp)
  target_include_directories(
    flow-uring-retirement-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_link_libraries(flow-uring-retirement-test PRIVATE flow-linux-uring)
  target_link_options(
    flow-uring-retirement-test
    PRIVATE
    "LINKER:--wrap=io_uring_register_files_sparse"
    "LINKER:--wrap=io_uring_register_buffers_sparse"
    "LINKER:--wrap=io_uring_register_files_update_tag"
    "LINKER:--wrap=io_uring_register_buffers_update_tag"
    "LINKER:--wrap=io_uring_unregister_files"
    "LINKER:--wrap=io_uring_unregister_buffers"
    "LINKER:--wrap=io_uring_clone_buffers"
  )
  add_test(NAME flow.uring-retirement COMMAND flow-uring-retirement-test)
  add_test(
    NAME flow.uring-file-admission
    COMMAND flow-uring-retirement-test file-admission
  )
  set_tests_properties(
    flow.uring-retirement flow.uring-file-admission
    PROPERTIES
    LABELS unit
    TIMEOUT
    20
  )
  list(APPEND io_test_targets flow-uring-retirement-test)
  add_executable(flow-uring-native-test uring_native.cpp)
  target_include_directories(
    flow-uring-native-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_link_libraries(
    flow-uring-native-test
    PRIVATE flow-linux-uring Threads::Threads
  )
  target_link_options(
    flow-uring-native-test
    PRIVATE
    "LINKER:--wrap=io_uring_queue_init_params"
    "LINKER:--wrap=io_uring_submit"
    "LINKER:--wrap=io_uring_minor_version"
    "LINKER:--wrap=uname"
  )
  add_test(
    NAME flow.uring-provisioning
    COMMAND flow-uring-native-test provisioning
  )
  add_test(NAME flow.uring-native COMMAND flow-uring-native-test local)
  add_test(NAME flow.uring-fixed COMMAND flow-uring-native-test fixed-local)
  set_tests_properties(
    flow.uring-provisioning flow.uring-native flow.uring-fixed
    PROPERTIES
    LABELS integration
    TIMEOUT
    20
  )
  if(FLOW_TEST_NAMED_URING)
    add_executable(flow-uring-clone-test consumer/files.cpp)
    target_link_libraries(
      flow-uring-clone-test
      PRIVATE flow-linux-uring PkgConfig::FlowLiburing
    )
    target_link_options(
      flow-uring-clone-test
      PRIVATE "LINKER:--wrap=io_uring_submit"
    )
    add_test(
      NAME flow.uring-clone-named
      COMMAND
      flow-uring-clone-test
      clone-pinned
      "${uring_baseline_release}"
      "${uring_baseline_build}"
    )
    set_tests_properties(
      flow.uring-clone-named
      PROPERTIES
      LABELS named-uring
      TIMEOUT
      20
    )
    list(APPEND io_test_targets flow-uring-clone-test)
    add_test(
      NAME flow.uring-named
      COMMAND
      flow-uring-native-test
      pinned
      "${uring_baseline_release}"
      "${uring_baseline_build}"
    )
    set_tests_properties(
      flow.uring-named
      PROPERTIES
      LABELS named-uring
      TIMEOUT
      20
    )
    add_test(
      NAME flow.uring-fixed-named
      COMMAND
      flow-uring-native-test
      fixed-pinned
      "${uring_baseline_release}"
      "${uring_baseline_build}"
    )
    set_tests_properties(
      flow.uring-fixed-named
      PROPERTIES
      LABELS named-uring
      TIMEOUT
      20
    )
  endif()
  list(APPEND io_test_targets flow-uring-native-test)
  add_executable(flow-files-test files.cpp)
  target_include_directories(
    flow-files-test
    SYSTEM
    PRIVATE "${BOOST_UT_INCLUDE_DIR}"
  )
  target_link_libraries(flow-files-test PRIVATE flow-linux-uring)
  target_link_options(
    flow-files-test
    PRIVATE
    "LINKER:--wrap=io_uring_submit"
    "LINKER:--wrap=io_uring_wait_cqe_timeout"
    "LINKER:--wrap=io_uring_wait_cqes_min_timeout"
  )
  target_link_libraries(flow-files-test PRIVATE Threads::Threads)
  add_test(NAME flow.files-native COMMAND flow-files-test local)
  add_test(NAME flow.uring-poll-config COMMAND flow-files-test poll-config)
  set_tests_properties(
    flow.files-native flow.uring-poll-config
    PROPERTIES
    LABELS integration
    TIMEOUT
    20
  )
  add_executable(flow-file-delivery-test consumer/file_delivery.cpp)
  target_link_libraries(
    flow-file-delivery-test
    PRIVATE flow::linux_uring flow::extensions flow::hosted
  )
  add_test(NAME flow.file-delivery-native COMMAND flow-file-delivery-test)
  set_tests_properties(
    flow.file-delivery-native
    PROPERTIES
    LABELS integration
    TIMEOUT
    20
  )
  list(APPEND io_test_targets flow-file-delivery-test)
  if(FLOW_TEST_NAMED_URING)
    add_executable(flow-uring-batch-test uring_batch.cpp)
    target_include_directories(
      flow-uring-batch-test
      SYSTEM
      PRIVATE "${BOOST_UT_INCLUDE_DIR}"
    )
    # Compile the park-boundary latches only into this fixture.
    target_sources(
      flow-uring-batch-test
      PRIVATE
      "${PROJECT_SOURCE_DIR}/src/io/uring/poll/batch_issuer.cpp"
      "${PROJECT_SOURCE_DIR}/src/io/uring/ring.cpp"
    )
    target_compile_definitions(
      flow-uring-batch-test
      PRIVATE
      FLOW_TEST_BATCH_SELECTION
      "FLOW_URING_MAJOR=${uring_baseline_major}"
      "FLOW_URING_MINOR=${uring_baseline_minor}"
    )
    target_include_directories(
      flow-uring-batch-test
      PRIVATE
      "${PROJECT_SOURCE_DIR}/src/io/uring"
      "${PROJECT_BINARY_DIR}/tests/uring-fixture"
    )
    target_link_libraries(
      flow-uring-batch-test
      PRIVATE
      flow-linux-uring
      PkgConfig::FlowLiburing
      flow-operation-control
      Threads::Threads
    )
    target_link_options(
      flow-uring-batch-test
      PRIVATE
      "LINKER:--wrap=io_uring_submit"
      "LINKER:--wrap=io_uring_queue_init_params"
      "LINKER:--wrap=io_uring_queue_exit"
      "LINKER:--wrap=io_uring_get_events"
      "LINKER:--wrap=__io_uring_get_cqe"
      "LINKER:--wrap=read"
      "LINKER:--wrap=write"
      "LINKER:--wrap=io_uring_wait_cqe_timeout"
      "LINKER:--wrap=io_uring_wait_cqes_min_timeout"
    )
    foreach(
      fixture
      IN
      ITEMS
      native
      retire
      setup-failure
      kernel-progress
      publish-before-park
      publish-after-park
      idle-close
      grant-selection
      reverse-ack-before
      reverse-ack-after
      reverse-completion-before
      reverse-completion-after
      reverse-delayed-stop
      reverse-idle
      reverse-quiet-ack
      ack-short
    )
      add_test(
        NAME "flow.uring-separate-batch-${fixture}"
        COMMAND flow-uring-batch-test "${fixture}"
      )
      set_tests_properties(
        "flow.uring-separate-batch-${fixture}"
        PROPERTIES
        LABELS "integration;named-uring"
        TIMEOUT
        10
      )
    endforeach()
    list(APPEND io_test_targets flow-uring-batch-test)
    foreach(
      mode
      IN
      ITEMS
      normal
      sqpoll
      normal-workers
      sqpoll-workers
      normal-batch
      sqpoll-batch
      normal-batch-workers
      sqpoll-batch-workers
    )
      add_test(
        NAME "flow.uring-poll-${mode}-named"
        COMMAND
        flow-files-test
        "poll-${mode}"
        "${uring_baseline_release}"
        "${uring_baseline_build}"
      )
      set_tests_properties(
        "flow.uring-poll-${mode}-named"
        PROPERTIES
        LABELS named-uring
        TIMEOUT
        20
      )
    endforeach()
  endif()
  list(APPEND io_test_targets flow-files-test)

  foreach(
    test
    IN
    ITEMS
    flow-uring-retirement-test
    flow-uring-native-test
    flow-files-test
    flow-uring-send-test
    flow-uring-bundle-test
  )
    target_include_directories(
      "${test}"
      PRIVATE "${PROJECT_SOURCE_DIR}/src/io/uring"
    )
    target_link_libraries(
      "${test}"
      PRIVATE PkgConfig::FlowLiburing flow-operation-control
    )
  endforeach()
  target_include_directories(
    flow-files-test
    PRIVATE "${PROJECT_SOURCE_DIR}/src/io/files"
  )
endif()

foreach(target IN LISTS io_test_targets)
  set_target_properties(
    "${target}"
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
    COMPILE_WARNING_AS_ERROR
    ON
  )
  target_compile_options(
    "${target}"
    PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
  )
endforeach()

get_property(consumer_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
add_test(
  NAME flow.io-installed-consumer
  COMMAND
  "${CMAKE_COMMAND}"
  -Devidence_suite=io
  "-Devidence_runner=$<TARGET_FILE:flow-ctest-evidence>"
  "-Dproducer_build=${PROJECT_BINARY_DIR}"
  "-Dproducer_libdir=${CMAKE_INSTALL_LIBDIR}"
  "-Dexpect_linux_uring=${FLOW_BUILD_URING}"
  "-Dconsumer_named_uring=${FLOW_TEST_NAMED_URING}"
  -Dconsumer_parallel=2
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
  flow.io-installed-consumer
  PROPERTIES
  LABELS consumer
  TIMEOUT
  180
)
if(FLOW_TEST_NAMED_URING)
  set_property(
    TEST flow.io-installed-consumer
    APPEND
    PROPERTY
    LABELS named-uring
  )
endif()
