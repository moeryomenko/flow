execute_process(COMMAND "${PROGRAM}" RESULT_VARIABLE result
  OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(result STREQUAL "0" OR NOT error MATCHES "Sched-Flow execution profiles are incompatible")
  message(FATAL_ERROR "Expected profile mismatch diagnostic, got ${result}: ${output}${error}")
endif()
