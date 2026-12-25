# Share the registration, never a build tree, prefix or consumer binary.
function(add_flow_core_consumer runner)
  set(tests "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
  cmake_path(GET tests PARENT_PATH root)
  get_property(consumer_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  add_test(
    NAME flow.installed-consumer
    COMMAND
    "${CMAKE_COMMAND}"
    -Devidence_suite=core
    "-Devidence_runner=${runner}"
    "-Dproducer_build=${PROJECT_BINARY_DIR}"
    "-Dproducer_libdir=${CMAKE_INSTALL_LIBDIR}"
    "-Dconsumer_source=${tests}/consumer"
    "-Dhosted_test_source=${tests}/hosted/hosted.cpp"
    "-Dhosted_example_source=${tests}/native-examples/hosted.cpp"
    "-Dtry_schedule_test_source=${tests}/try_schedule"
    "-Dtry_schedule_audit_script=${root}/src/try_schedule/audit.cmake"
    "-Dexpect_try_schedule=${FLOW_ENABLE_TRY_SCHEDULE}"
    "-Dexpect_bulk=${FLOW_ENABLE_BULK}"
    "-Dexpect_linux_uring=$<TARGET_EXISTS:flow-linux-uring>"
    "-Dexpect_runtime=$<TARGET_EXISTS:flow-runtime>"
    "-Dexpect_transport=$<TARGET_EXISTS:flow-transport>"
    "-Dexpect_execution=$<TARGET_EXISTS:flow-execution>"
    "-Dtest_root=${CMAKE_CURRENT_BINARY_DIR}"
    "-Dgenerator=${CMAKE_GENERATOR}"
    "-Dgenerator_platform=${CMAKE_GENERATOR_PLATFORM}"
    "-Dgenerator_toolset=${CMAKE_GENERATOR_TOOLSET}"
    "-Dmulti_config=${consumer_multi_config}"
    "-Dcompiler=${CMAKE_CXX_COMPILER}"
    "-Dconfig=$<CONFIG>"
    "-Dctest=${CMAKE_CTEST_COMMAND}"
    -P
    "${tests}/installed-consumer.cmake"
  )
  set_tests_properties(
    flow.installed-consumer
    PROPERTIES
    LABELS consumer
    TIMEOUT
    360
    PROCESSORS 2
  )
endfunction()
