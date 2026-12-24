cmake_minimum_required(VERSION 4.4)
include("${CMAKE_CURRENT_LIST_DIR}/CTestEvidence.cmake")

string(RANDOM LENGTH 16 run_id)
set(work_dir "${test_root}/installed-consumer-${run_id}")
set(prefix "${work_dir}/original prefix")
set(moved_prefix "${work_dir}/moved prefix")
set(consumer_build "${work_dir}/build")
file(MAKE_DIRECTORY "${work_dir}")
begin_test_evidence("${evidence_suite}" "${producer_build}")
include("${CMAKE_CURRENT_LIST_DIR}/ConsumerTests.cmake")
record_expected_tests(${required_tests})

set(config_args)
set(evidence_config_args)
if(NOT config STREQUAL "")
  set(config_args --config "${config}")
  set(evidence_config_args --config "${config}")
endif()
record_command(
  install
  "${CMAKE_COMMAND}"
  --install
  "${producer_build}"
  --prefix
  "${prefix}"
  ${config_args}
)
require_command(install)
file(RENAME "${prefix}" "${moved_prefix}")
file(COPY "${consumer_source}" DESTINATION "${work_dir}")
cmake_path(GET consumer_source FILENAME consumer_directory)
if(DEFINED hosted_test_source AND DEFINED hosted_example_source)
  cmake_path(GET hosted_example_source PARENT_PATH example_dir)
  cmake_path(GET hosted_test_source PARENT_PATH hosted_test_dir)
  file(
    COPY
    "${example_dir}/pipe.cpp"
    "${example_dir}/scheduling.cpp"
    "${hosted_test_dir}/hosted-scenarios.hpp"
    "${hosted_test_dir}/hosted-consumer.cpp"
    DESTINATION "${work_dir}/consumer"
  )
  file(
    COPY_FILE
    "${hosted_test_source}"
    "${work_dir}/consumer/hosted-scenarios.cpp"
  )
  file(
    COPY_FILE
    "${hosted_example_source}"
    "${work_dir}/consumer/hosted-example.cpp"
  )
endif()

if(DEFINED managed_example_source)
  file(
    COPY "${managed_example_source}" "${managed_probe_header}"
    DESTINATION "${work_dir}/consumer"
  )
endif()

if(DEFINED execution_example_source)
  file(
    COPY_FILE
    "${execution_example_source}"
    "${work_dir}/${consumer_directory}/example.cpp"
  )
  cmake_path(GET execution_example_source PARENT_PATH public_example_dir)
  file(
    COPY
    "${public_example_dir}/pipe.cpp"
    "${public_example_dir}/scheduling.cpp"
    "${public_example_dir}/hosted.cpp"
    DESTINATION "${work_dir}/${consumer_directory}/examples"
  )
  if(expect_runtime)
    file(
      COPY "${public_example_dir}/managed.cpp"
      DESTINATION "${work_dir}/${consumer_directory}/examples"
    )
  endif()
endif()
if(DEFINED execution_replacement_source)
  cmake_path(GET execution_replacement_source PARENT_PATH execution_test_dir)
  file(
    COPY_FILE
    "${execution_replacement_source}"
    "${work_dir}/${consumer_directory}/parallel-replacement-scenarios.cpp"
  )
  file(
    COPY "${execution_test_dir}/parallel-replacement-scenarios.hpp"
    DESTINATION "${work_dir}/${consumer_directory}"
  )
  file(
    COPY_FILE
    "${execution_test_dir}/parallel-replacement-consumer.cpp"
    "${work_dir}/${consumer_directory}/parallel-replacement.cpp"
  )
endif()

set(try_schedule_arg)
if(DEFINED expect_try_schedule)
  file(COPY "${try_schedule_test_source}" DESTINATION "${work_dir}/consumer")
  file(
    COPY_FILE
    "${try_schedule_audit_script}"
    "${work_dir}/consumer/try_schedule/audit.cmake"
  )
  set(try_schedule_arg "-Dexpect_try_schedule=${expect_try_schedule}")
endif()

set(linux_uring_arg)
if(DEFINED expect_linux_uring)
  set(linux_uring_arg "-Dexpect_linux_uring=${expect_linux_uring}")
endif()

set(test_dependency_args)
if(DEFINED consumer_ut_include)
  list(
    APPEND test_dependency_args "-Dconsumer_ut_include=${consumer_ut_include}"
  )
endif()

set(profile_args)
foreach(component IN ITEMS bulk runtime transport execution)
  if(DEFINED expect_${component})
    list(APPEND profile_args "-Dexpect_${component}=${expect_${component}}")
  endif()
endforeach()

set(named_uring_arg)
if(DEFINED consumer_named_uring)
  set(named_uring_arg "-Dnamed_uring=${consumer_named_uring}")
  if(consumer_named_uring)
    list(
      APPEND
      named_uring_arg
      "-Dnamed_uring_fixture=${CMAKE_CURRENT_LIST_DIR}/UringBaseline.cmake"
    )
  endif()
endif()

set(generator_args -G "${generator}")
if(generator_platform)
  list(APPEND generator_args -A "${generator_platform}")
endif()
if(generator_toolset)
  list(APPEND generator_args -T "${generator_toolset}")
endif()

if(multi_config)
  set(consumer_config_arg "-DCMAKE_CONFIGURATION_TYPES=${config}")
else()
  set(consumer_config_arg "-DCMAKE_BUILD_TYPE=${config}")
endif()
foreach(test IN LISTS required_tests)
  list(APPEND evidence_config_args --require "${test}")
endforeach()

producer_toolchain_args("${producer_build}" "${config}" toolchain_args)
if(evidence_suite STREQUAL "graph")
  # Use a separate configure so the positive lookup cannot supply a cached result.
  set(retired_source "${work_dir}/retired-component")
  file(MAKE_DIRECTORY "${retired_source}")
  file(WRITE "${retired_source}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 4.4)
project(retired_component LANGUAGES CXX)
set(retired_component flow)
find_package(flow CONFIG REQUIRED COMPONENTS ${retired_component})
]=])
  record_command(retired-component
    "${CMAKE_COMMAND}" -S "${retired_source}" -B "${work_dir}/retired-build"
    ${generator_args} "-DCMAKE_CXX_COMPILER=${compiler}" ${toolchain_args}
    "${consumer_config_arg}" "-Dflow_DIR=${moved_prefix}/${producer_libdir}/cmake/flow")
  file(READ "${evidence_dir}/retired-component.stderr" diagnostic)
  if(command_result STREQUAL "0" OR NOT diagnostic MATCHES "flow_FOUND.*FALSE")
    message(FATAL_ERROR "Expected rejection of the retired component: ${diagnostic}")
  endif()
endif()
record_command(
  configure
  "${CMAKE_COMMAND}"
  -S
  "${work_dir}/${consumer_directory}"
  -B
  "${consumer_build}"
  ${generator_args}
  "-DCMAKE_CXX_COMPILER=${compiler}"
  ${toolchain_args}
  "${consumer_config_arg}"
  "-DCMAKE_PREFIX_PATH=${moved_prefix}"
  "-Dproducer_libdir=${producer_libdir}"
  ${profile_args}
  ${test_dependency_args}
  ${linux_uring_arg}
  ${named_uring_arg}
  ${try_schedule_arg}
)
save_build_evidence("${consumer_build}" configure)
require_command(configure)
set(build_parallel_args)
if(DEFINED consumer_parallel)
  set(build_parallel_args --parallel "${consumer_parallel}")
endif()
build_with_evidence("${consumer_build}" ${config_args} ${build_parallel_args})
run_evidence_ctest(
  "${consumer_build}" ${evidence_config_args} ${allowed_skip_args}
)
file(REMOVE_RECURSE "${work_dir}")
