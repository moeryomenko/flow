function(create_evidence_directory suite producer)
  if(NOT suite MATCHES "^[a-z][a-z0-9-]*$")
    message(FATAL_ERROR "Invalid evidence suite: ${suite}")
  endif()
  if(DEFINED ENV{FLOW_TEST_EVIDENCE_DIR})
    set(root "$ENV{FLOW_TEST_EVIDENCE_DIR}")
  else()
    set(root "${producer}/test-evidence")
  endif()
  if(NOT IS_ABSOLUTE "${root}")
    message(
      FATAL_ERROR "The CTest evidence directory must be absolute: ${root}"
    )
  endif()
  file(MAKE_DIRECTORY "${work_dir}" "${root}")
  file(REAL_PATH "${work_dir}" work_path)
  file(REAL_PATH "${root}" root_path)
  cmake_path(IS_PREFIX work_path "${root_path}" NORMALIZE inside_work)
  if(inside_work)
    message(FATAL_ERROR "CTest evidence must survive cleanup of ${work_dir}")
  endif()
  set(directory "${root}/${suite}-${run_id}")
  if(EXISTS "${directory}")
    message(FATAL_ERROR "CTest evidence directory already exists: ${directory}")
  endif()
  file(MAKE_DIRECTORY "${directory}")
  set(evidence_dir "${directory}" PARENT_SCOPE)
endfunction()

function(begin_test_evidence suite producer)
  create_evidence_directory("${suite}" "${producer}")
  file(WRITE "${evidence_dir}/suite.txt" "${suite}\n")
  set(evidence_dir "${evidence_dir}" PARENT_SCOPE)
endfunction()

function(record_command phase)
  string(REPLACE ";" "\n" invocation "${ARGN}")
  file(WRITE "${evidence_dir}/${phase}.argv" "${invocation}\n")
  # Log before spawning, so a CTest timeout leaves an identifiable open phase.
  # Use file times so SOURCE_DATE_EPOCH does not freeze these timestamps.
  file(TIMESTAMP "${evidence_dir}/${phase}.argv" started "%Y-%m-%dT%H:%M:%S.%fZ" UTC)
  file(APPEND "${evidence_dir}/phases.tsv" "${started}\t${phase}\tstart\n")
  execute_process(
    COMMAND ${ARGN}
    OUTPUT_FILE "${evidence_dir}/${phase}.log"
    ERROR_FILE "${evidence_dir}/${phase}.stderr"
    RESULT_VARIABLE result
  )
  file(WRITE "${evidence_dir}/${phase}.exit" "${result}\n")
  file(TIMESTAMP "${evidence_dir}/${phase}.exit" finished "%Y-%m-%dT%H:%M:%S.%fZ" UTC)
  file(APPEND "${evidence_dir}/phases.tsv" "${finished}\t${phase}\tend\t${result}\n")
  set(command_result "${result}" PARENT_SCOPE)
endfunction()

function(record_expected_tests)
  file(WRITE "${evidence_dir}/required-tests.txt" "")
  foreach(test IN LISTS ARGN)
    file(APPEND "${evidence_dir}/required-tests.txt" "${test}\n")
  endforeach()
endfunction()

function(record_unstarted_ctest phase)
  set(reason "CTest was not started because ${phase} failed")
  file(WRITE "${evidence_dir}/ctest.not-run" "${reason}\n")
  if(NOT EXISTS "${evidence_dir}/required-tests.txt")
    return()
  endif()
  file(STRINGS "${evidence_dir}/required-tests.txt" tests)
  list(LENGTH tests count)
  set(xml "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n")
  string(
    APPEND
    xml
    "<testsuite name=\"CTest not started\" tests=\"${count}\" failures=\"0\" skipped=\"${count}\">\n"
  )
  foreach(test IN LISTS tests)
    string(REPLACE "&" "&amp;" test "${test}")
    string(REPLACE "<" "&lt;" test "${test}")
    string(REPLACE "\"" "&quot;" test "${test}")
    string(
      APPEND
      xml
      "  <testcase name=\"${test}\" status=\"notrun\"><skipped message=\"${reason}\"/></testcase>\n"
    )
  endforeach()
  string(APPEND xml "</testsuite>\n")
  file(WRITE "${evidence_dir}/ctest-not-run.xml" "${xml}")
endfunction()

macro(require_command phase)
  if(NOT command_result STREQUAL "0")
    if("${phase}" MATCHES "^(install|configure|build)$")
      record_unstarted_ctest("${phase}")
    endif()
    file(READ "${evidence_dir}/${phase}.stderr" diagnostic)
    message(
      FATAL_ERROR
      "${phase} failed (${command_result}). See ${evidence_dir}\n${diagnostic}"
    )
  endif()
endmacro()

function(save_build_evidence binary destination)
  file(MAKE_DIRECTORY "${evidence_dir}/${destination}")
  foreach(
    path
    IN
    ITEMS CMakeCache.txt CMakeFiles/CMakeConfigureLog.yaml compile_commands.json
  )
    if(EXISTS "${binary}/${path}")
      file(
        COPY "${binary}/${path}"
        DESTINATION "${evidence_dir}/${destination}"
      )
    endif()
  endforeach()
endfunction()

function(build_with_evidence binary)
  record_command(build "${CMAKE_COMMAND}" --build "${binary}" --verbose ${ARGN})
  save_build_evidence("${binary}" build)
  if(NOT command_result STREQUAL "0")
    set(build_result "${command_result}")
    set(ctest_config_args)
    if(NOT config STREQUAL "")
      set(ctest_config_args -C "${config}")
    endif()
    record_command(
      registered
      "${ctest}"
      --test-dir
      "${binary}"
      ${ctest_config_args}
      --show-only=json-v1
    )
    set(command_result "${build_result}")
  endif()
  require_command(build)
endfunction()

function(producer_toolchain_args build config result)
  string(TOUPPER "${config}" active_config)
  set(
    entries
    CMAKE_C_FLAGS
    CMAKE_CXX_FLAGS
    CMAKE_EXE_LINKER_FLAGS
    CMAKE_SHARED_LINKER_FLAGS
    CMAKE_MODULE_LINKER_FLAGS
    CMAKE_STATIC_LINKER_FLAGS
  )
  if(NOT active_config STREQUAL "")
    foreach(entry IN LISTS entries)
      list(APPEND entries "${entry}_${active_config}")
    endforeach()
  endif()
  list(
    APPEND entries
    CMAKE_TOOLCHAIN_FILE
    CMAKE_C_COMPILER
    CMAKE_C_COMPILER_TARGET
    CMAKE_C_COMPILER_EXTERNAL_TOOLCHAIN
    CMAKE_C_COMPILER_ARG1
    CMAKE_C_COMPILER_LAUNCHER
    CMAKE_C_LINKER_LAUNCHER
    CMAKE_CXX_COMPILER_TARGET
    CMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN
    CMAKE_CXX_COMPILER_ARG1
    CMAKE_CXX_COMPILER_LAUNCHER
    CMAKE_CXX_LINKER_LAUNCHER
    CMAKE_LINKER_TYPE
    CMAKE_SYSROOT
    CMAKE_SYSROOT_COMPILE
    CMAKE_SYSROOT_LINK
    CMAKE_OSX_ARCHITECTURES
    CMAKE_OSX_DEPLOYMENT_TARGET
    CMAKE_OSX_SYSROOT
  )
  load_cache("${build}" READ_WITH_PREFIX producer_ ${entries})
  set(arguments -DCMAKE_EXPORT_COMPILE_COMMANDS=ON)
  foreach(entry IN LISTS entries)
    if(DEFINED producer_${entry})
      string(REPLACE ";" "\\;" value "${producer_${entry}}")
      list(APPEND arguments "-D${entry}=${value}")
    endif()
  endforeach()
  set(${result} "${arguments}" PARENT_SCOPE)
endfunction()

function(run_evidence_ctest binary)
  if(NOT DEFINED evidence_runner OR NOT EXISTS "${evidence_runner}")
    message(
      FATAL_ERROR
      "Native CTest evidence runner is unavailable: ${evidence_runner}"
    )
  endif()
  record_command(
    test-audit
    "${evidence_runner}"
    --ctest
    "${ctest}"
    --build-dir
    "${binary}"
    --output
    "${evidence_dir}/ctest"
    ${ARGN}
  )
  require_command(test-audit)
endfunction()
