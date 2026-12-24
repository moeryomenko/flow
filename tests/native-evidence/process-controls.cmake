cmake_minimum_required(VERSION 4.4)
string(RANDOM LENGTH 16 run_id)
set(root "${test_root}/evidence-controls-${run_id}")
file(MAKE_DIRECTORY "${root}")

function(control name cases expected_code expected_problem)
  set(dir "${root}/${name}")
  file(MAKE_DIRECTORY "${dir}")
  file(WRITE "${dir}/CTestTestfile.cmake" "${cases}")
  execute_process(
    COMMAND
    "${runner}"
    --ctest
    "${ctest}"
    --build-dir
    "${dir}"
    --output
    "${dir}/evidence"
    ${ARGN}
    RESULT_VARIABLE result
  )
  file(WRITE "${dir}/runner.exit" "${result}\n")

  if(NOT result STREQUAL "${expected_code}")
    message(
      FATAL_ERROR "${name}: expected exit ${expected_code}, got ${result}"
    )
  endif()
  file(READ "${dir}/evidence/ctest.exit" outer_exit)
  string(STRIP "${outer_exit}" outer_exit)

  if(name STREQUAL "empty")
    if(outer_exit STREQUAL "0")
      message(FATAL_ERROR "empty: CTest unexpectedly succeeded")
    endif()
  elseif(NOT outer_exit STREQUAL "0")
    message(FATAL_ERROR "${name}: CTest unexpectedly failed: ${outer_exit}")
  endif()
  file(READ "${dir}/evidence/verdict.json" verdict)

  if(name STREQUAL "complete")
    string(JSON mandatory GET "${verdict}" cases mandatory status)
    string(JSON other_status GET "${verdict}" cases other status)

    if(NOT mandatory STREQUAL "passed" OR NOT other_status STREQUAL "passed")
      message(FATAL_ERROR "complete: incorrect case results: ${verdict}")
    endif()
  elseif(name STREQUAL "allowed-skip")
    string(JSON status GET "${verdict}" cases mandatory status)
    string(JSON reason GET "${verdict}" cases mandatory reason)

    if(NOT status STREQUAL "skipped" OR NOT reason STREQUAL "Optional facility outside the selected profile")
      message(FATAL_ERROR "allowed-skip: incorrect case result: ${verdict}")
    endif()
  endif()

  if(NOT expected_problem STREQUAL "" AND NOT verdict MATCHES "${expected_problem}")
    message(FATAL_ERROR "${name}: expected ${expected_problem}, got ${verdict}")
  endif()

  if(expected_code EQUAL 0)
    string(JSON count LENGTH "${verdict}" problems)

    if(NOT count EQUAL 0)
      message(FATAL_ERROR "${name}: unexpected problems: ${verdict}")
    endif()
  endif()
endfunction()
set(other "add_test(other \"${CMAKE_COMMAND}\" -E true)\n")
set(required "add_test(mandatory \"${CMAKE_COMMAND}\" -E true)\n")
control(complete "${other}${required}" 0 "" --require mandatory)
file(WRITE "${root}/required.txt" "mandatory\n")
control(
  missing "${other}"
  1 "missing registration: mandatory" --require-file "${root}/required.txt"
)
control(empty "${required}" 1 "empty CTest selection" --filter "^absent$")
file(WRITE "${root}/skip.cmake" "cmake_language(EXIT 77)\n")
set(
  skip
  "add_test(mandatory \"${CMAKE_COMMAND}\" -P \"${root}/skip.cmake\")\nset_tests_properties(mandatory PROPERTIES SKIP_RETURN_CODE 77)\n"
)
control(
  required-skip "${other}${skip}"
  1 "unexpected skip: mandatory" --require mandatory
)
control(
  allowed-skip "${other}${skip}"
  0 "" --allow-skip mandatory "Optional facility outside the selected profile"
)
file(WRITE "${root}/pass.cmake" "cmake_language(EXIT 0)\n")
set(
  nested
  "add_test(mandatory \"${CMAKE_COMMAND}\" -Devidence_suite=nested -P \"${root}/pass.cmake\")\n"
)
control(missing-child "${nested}" 1 "missing child report: nested")
file(
  WRITE
  "${root}/child.cmake"
  "cmake_minimum_required(VERSION 4.4)\ninclude(\"${source}/CTestEvidence.cmake\")\nset(work_dir \"${root}/bad-build\")\nset(ctest \"${ctest}\")\nset(run_id test)\nset(config \"\")\nbegin_test_evidence(nested unused)\nrecord_expected_tests(child-case)\nrecord_command(configure \"${CMAKE_COMMAND}\" -E true)\nbuild_with_evidence(\"${root}/bad-build\")\n"
)
file(
  WRITE
  "${root}/wrapper.cmake"
  "execute_process(COMMAND \"${CMAKE_COMMAND}\" -P \"${root}/child.cmake\" RESULT_VARIABLE result)\nif(result EQUAL 0)\n message(FATAL_ERROR \"build unexpectedly passed\")\nendif()\n"
)
set(
  build_fail
  "add_test(mandatory \"${CMAKE_COMMAND}\" -P \"${root}/wrapper.cmake\")\n"
)
control(
  child-build "${build_fail}"
  1 "missing or unsuccessful child build: nested" --child nested
)
set(child "${root}/child-build/evidence/children/nested-test")

foreach(
  path
  IN
  ITEMS build.exit registered.log required-tests.txt ctest-not-run.xml
)
  if(NOT EXISTS "${child}/${path}")
    message(FATAL_ERROR "child-build: missing ${path}")
  endif()
endforeach()
file(READ "${child}/build.exit" build_exit)
file(READ "${child}/required-tests.txt" inventory)
file(READ "${child}/ctest-not-run.xml" unstarted)

if(build_exit MATCHES "^0" OR NOT inventory STREQUAL "child-case\n" OR NOT unstarted MATCHES "name=\"child-case\" status=\"notrun\"" OR NOT unstarted MATCHES "build failed" OR EXISTS "${child}/ctest/results.xml")
  message(FATAL_ERROR "child-build: invalid unstarted CTest evidence")
endif()
execute_process(
  COMMAND "${controls}" "${root}" process
  RESULT_VARIABLE native_result
)

if(NOT native_result EQUAL 0)
  message(
    FATAL_ERROR "Native evidence process assertions failed: ${native_result}"
  )
endif()
file(REMOVE_RECURSE "${root}")
