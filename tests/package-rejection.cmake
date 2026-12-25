cmake_minimum_required(VERSION 4.4)
include("${CMAKE_CURRENT_LIST_DIR}/CTestEvidence.cmake")

set(generator Ninja)
if(case STREQUAL "multi-custom-rtti")
  set(generator "Ninja Multi-Config")
  set(feature rtti)
  set(configuration Ship)
  set(flags -DCMAKE_CONFIGURATION_TYPES=Ship -DCMAKE_CXX_FLAGS_SHIP=-fno-rtti)
elseif(case MATCHES "^(global|release|multi-release)-(exceptions|rtti)$")
  set(mode "${CMAKE_MATCH_1}")
  set(feature "${CMAKE_MATCH_2}")
  load_cache("${producer_build}" READ_WITH_PREFIX producer_
    CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_RELEASE)
  if(mode STREQUAL "global")
    set(configuration "<none>")
    set(flags -DCMAKE_BUILD_TYPE=
      "-DCMAKE_CXX_FLAGS=${producer_CMAKE_CXX_FLAGS} -fno-${feature}")
  else()
    set(configuration Release)
    set(flags "-DCMAKE_CXX_FLAGS_RELEASE=${producer_CMAKE_CXX_FLAGS_RELEASE} -fno-${feature}")
    if(mode STREQUAL "multi-release")
      set(generator "Ninja Multi-Config")
      list(APPEND flags -DCMAKE_TRY_COMPILE_CONFIGURATION=Debug)
    else()
      list(APPEND flags -DCMAKE_BUILD_TYPE=Release)
    endif()
  endif()
else()
  message(FATAL_ERROR "Unknown package rejection case '${case}'")
endif()

string(RANDOM LENGTH 16 run_id)
set(work_dir "${test_root}/package-${case}-${run_id}")
# A rejected configuration has no successful build or child CTest report.
create_evidence_directory("package-${case}" "${producer_build}")
producer_toolchain_args("${producer_build}" "${config}" toolchain_args)
record_command(configure "${CMAKE_COMMAND}"
  -S "${CMAKE_CURRENT_LIST_DIR}/.." -B "${work_dir}" -G "${generator}"
  "-DCMAKE_CXX_COMPILER=${compiler}" ${toolchain_args}
  -DBUILD_TESTING=OFF ${flags})
save_build_evidence("${work_dir}" configure)
file(READ "${evidence_dir}/configure.stderr" stderr)
string(TOLOWER "${stderr}" compiler_output)
if(NOT command_result MATCHES "^[1-9][0-9]*$"
   OR NOT stderr MATCHES "flow requires C\\+\\+23"
   OR NOT stderr MATCHES "Rejected build configuration '${configuration}'[.]"
   OR NOT compiler_output MATCHES "${feature} must be enabled([^a-z0-9_]|$)")
  file(READ "${evidence_dir}/configure.log" stdout)
  message(FATAL_ERROR
    "${case}: expected rejection of '${configuration}' for disabled ${feature}. "
    "See ${evidence_dir}\n${stdout}${stderr}")
endif()
file(REMOVE_RECURSE "${work_dir}")
