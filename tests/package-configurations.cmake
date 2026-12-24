cmake_minimum_required(VERSION 4.4)
include("${CMAKE_CURRENT_LIST_DIR}/CTestEvidence.cmake")

string(RANDOM LENGTH 16 run_id)
set(work_dir "${test_root}/package-configurations-${run_id}")
begin_test_evidence("${evidence_suite}" "${producer_build}")
record_expected_tests(flow.installed-consumer)
producer_toolchain_args("${producer_build}" "${config}" toolchain_args)
load_cache(
  "${producer_build}"
  READ_WITH_PREFIX testdeps_
  FLOW_UT_INCLUDE
  BOOST_UT_INCLUDE_DIR nlohmann_json_DIR pugixml_DIR
  FLOW_REPORTER_FETCH_JSON
  FLOW_TEST_FETCH_PUGIXML
  FETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON
  FETCHCONTENT_SOURCE_DIR_PUGIXML
  FETCHCONTENT_FULLY_DISCONNECTED
)
set(test_dependency_args)
foreach(
  entry
  IN
  ITEMS
  FLOW_UT_INCLUDE
  BOOST_UT_INCLUDE_DIR nlohmann_json_DIR pugixml_DIR
  FLOW_REPORTER_FETCH_JSON
  FLOW_TEST_FETCH_PUGIXML
  FETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON
  FETCHCONTENT_SOURCE_DIR_PUGIXML
  FETCHCONTENT_FULLY_DISCONNECTED
)
  if(DEFINED testdeps_${entry})
    list(APPEND test_dependency_args "-D${entry}=${testdeps_${entry}}")
  endif()
endforeach()
set(
  configure_args
  -S
  "${project_source}"
  "-DCMAKE_CXX_COMPILER=${compiler}"
  ${toolchain_args}
  ${test_dependency_args}
)
set(
  flag_entries
  CMAKE_C_FLAGS
  CMAKE_CXX_FLAGS
  CMAKE_EXE_LINKER_FLAGS
  CMAKE_SHARED_LINKER_FLAGS
  CMAKE_MODULE_LINKER_FLAGS
  CMAKE_STATIC_LINKER_FLAGS
)
string(TOUPPER "${config}" active_config)
foreach(entry IN LISTS flag_entries)
  list(APPEND cached_flags "${entry}" "${entry}_${active_config}")
endforeach()
load_cache("${producer_build}" READ_WITH_PREFIX producer_ ${cached_flags})

function(expect_rejected name generator feature configuration)
  record_command(
    "${name}"
    "${CMAKE_COMMAND}"
    ${configure_args}
    -B
    "${work_dir}/${name}"
    -G
    "${generator}"
    -DBUILD_TESTING=OFF
    ${ARGN}
  )
  save_build_evidence("${work_dir}/${name}" "${name}")
  file(READ "${evidence_dir}/${name}.log" stdout)
  file(READ "${evidence_dir}/${name}.stderr" stderr)
  string(TOLOWER "${stderr}" compiler_output)
  if(command_result STREQUAL "0" OR NOT stderr MATCHES "flow requires C\\+\\+23" OR NOT stderr MATCHES "build configuration '${configuration}'" OR NOT compiler_output MATCHES "${feature} must be enabled")
    record_unstarted_ctest("configure control ${name}")
    message(
      FATAL_ERROR
      "${name}: expected rejection of '${configuration}' for disabled ${feature}:\n"
      "${stdout}${stderr}"
    )
  endif()
endfunction()

foreach(feature IN ITEMS exceptions rtti)
  expect_rejected(
    "release-${feature}"
    Ninja
    "${feature}"
    Release
    -DCMAKE_BUILD_TYPE=Release
    "-DCMAKE_CXX_FLAGS_RELEASE=${producer_CMAKE_CXX_FLAGS_RELEASE} -fno-${feature}"
  )
  expect_rejected(
    "multi-release-${feature}"
    "Ninja Multi-Config"
    "${feature}"
    Release
    -DCMAKE_TRY_COMPILE_CONFIGURATION=Debug
    "-DCMAKE_CXX_FLAGS_RELEASE=${producer_CMAKE_CXX_FLAGS_RELEASE} -fno-${feature}"
  )
  expect_rejected(
    "global-${feature}"
    Ninja
    "${feature}"
    "<none>"
    -DCMAKE_BUILD_TYPE=
    "-DCMAKE_CXX_FLAGS=${producer_CMAKE_CXX_FLAGS} -fno-${feature}"
  )
endforeach()
expect_rejected(
  "multi-custom-rtti"
  "Ninja Multi-Config"
  rtti
  Ship
  -DCMAKE_CONFIGURATION_TYPES=Ship
  -DCMAKE_CXX_FLAGS_SHIP=-fno-rtti
)

# Unused configuration flags must not affect a build with no build type.
set(custom_build "${work_dir}/custom-layout")
set(custom_flags)
foreach(entry IN LISTS flag_entries)
  list(
    APPEND
    custom_flags
    "-D${entry}=${producer_${entry}} ${producer_${entry}_${active_config}}"
  )
endforeach()
record_command(
  configure
  "${CMAKE_COMMAND}"
  ${configure_args}
  -B
  "${custom_build}"
  -G
  Ninja
  -DBUILD_TESTING=ON
  -DSCHED_FLOW_ENABLE_BULK=OFF
  -DCMAKE_BUILD_TYPE=
  -DCMAKE_TRY_COMPILE_CONFIGURATION=Release
  "-DCMAKE_CXX_FLAGS_DEBUG=-fno-rtti -fno-exceptions"
  "-DCMAKE_CXX_FLAGS_RELEASE=-fno-rtti -fno-exceptions"
  -DCMAKE_INSTALL_LIBDIR=nonstandard/libs
  ${custom_flags}
)
save_build_evidence("${custom_build}" configure)
require_command(configure)
set(config "")
build_with_evidence("${custom_build}")
run_evidence_ctest(
  "${custom_build}"
  --filter
  "^flow[.]installed-consumer$"
  --require
  flow.installed-consumer
  --child
  core
)
file(REMOVE_RECURSE "${work_dir}")
