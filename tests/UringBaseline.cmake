# Test-only provisioning. The default release and build identify the A4 guest.
set(uring_baseline_machine "x86_64")
set(uring_baseline_release "7.3.6-arch1-2")
set(uring_baseline_build "#1 SMP PREEMPT_DYNAMIC Sat, 28 Nov 2026 21:15:57 +0000")
set(uring_baseline_liburing "2.15")
string(REPLACE "." ";" uring_baseline_version "${uring_baseline_liburing}")
list(GET uring_baseline_version 0 uring_baseline_major)
list(GET uring_baseline_version 1 uring_baseline_minor)

function(named_uring_platform_matches machine release liburing result)
  if(machine STREQUAL uring_baseline_machine AND
     release MATCHES "^7[.]3([.][0-9]+)?([-+]|$)" AND
     liburing STREQUAL uring_baseline_liburing)
    set(${result} TRUE PARENT_SCOPE)
  else()
    set(${result} FALSE PARENT_SCOPE)
  endif()
endfunction()

function(require_named_uring liburing)
  execute_process(COMMAND uname -m OUTPUT_VARIABLE machine
    OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  execute_process(COMMAND uname -r OUTPUT_VARIABLE release
    OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  execute_process(COMMAND uname -v OUTPUT_VARIABLE build
    OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  named_uring_platform_matches("${machine}" "${release}" "${liburing}" supported)
  if(NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" OR NOT supported)
    message(FATAL_ERROR
      "Named io_uring tests require Linux x86-64 7.3 with liburing ${uring_baseline_liburing}. "
      "Observed ${CMAKE_HOST_SYSTEM_NAME} ${machine} ${release} with liburing ${liburing}.")
  endif()
  message(STATUS "Named io_uring test host: ${machine} ${release} ${build}, liburing ${liburing}")
  set(uring_baseline_release "${release}" PARENT_SCOPE)
  set(uring_baseline_build "${build}" PARENT_SCOPE)
endfunction()

function(configure_uring_fixture output)
  foreach(field IN ITEMS release build)
    string(REPLACE "\\" "\\\\" uring_fixture_${field} "${uring_baseline_${field}}")
    string(REPLACE "\"" "\\\"" uring_fixture_${field} "${uring_fixture_${field}}")
  endforeach()
  configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/io/baseline.hpp.in" "${output}" @ONLY)
endfunction()
