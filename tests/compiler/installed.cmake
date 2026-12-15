cmake_minimum_required(VERSION 4.4)
include("${CMAKE_CURRENT_LIST_DIR}/../CTestEvidence.cmake")

string(RANDOM LENGTH 16 run_id)
set(work_dir "${scratch}/${run_id}")
set(prefix "${work_dir}/original prefix")
set(relocated "${work_dir}/relocated prefix")
set(binary "${work_dir}/build")
begin_test_evidence("${evidence_suite}" "${producer_build}")
record_expected_tests(consumer.generated-flow)
set(config_args)
set(evidence_config_args)
if(NOT config STREQUAL "")
  set(config_args --config "${config}")
  set(evidence_config_args --config "${config}")
endif()
if(multi_config)
  set(consumer_config "-DCMAKE_CONFIGURATION_TYPES=${config}")
else()
  set(consumer_config "-DCMAKE_BUILD_TYPE=${config}")
endif()

record_command(install "${CMAKE_COMMAND}" --install "${producer_build}"
  --prefix "${prefix}" ${config_args})
require_command(install)
file(RENAME "${prefix}" "${relocated}")
producer_toolchain_args("${producer_build}" "${config}" toolchain_args)
record_command(configure "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_LIST_DIR}/consumer"
  -B "${binary}" -G "${generator}"
  "-DCMAKE_CXX_COMPILER=${compiler}" "${consumer_config}"
  "-DCMAKE_PREFIX_PATH=${relocated}" "-Dlibdir=${libdir}" "-Drecipe_tool=${tool}"
  ${toolchain_args})
save_build_evidence("${binary}" configure)
require_command(configure)
build_with_evidence("${binary}" ${config_args})
run_evidence_ctest("${binary}" ${evidence_config_args} --require consumer.generated-flow)
file(REMOVE_RECURSE "${work_dir}")
