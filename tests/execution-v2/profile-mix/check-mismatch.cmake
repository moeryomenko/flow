execute_process(
  COMMAND "${CMAKE_COMMAND}" --build "${build_dir}" --config "${config}" --target sched-flow-execution-profile-mismatch
  RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
set(report "${output}\n${error}")
if(result EQUAL 0 OR NOT report MATCHES "require_compat_execution_profile" OR
   NOT report MATCHES "[Uu]ndefined reference|[Uu]ndefined symbol|[Uu]nresolved external")
  message(FATAL_ERROR "Expected an incompatible profile link diagnostic; exit ${result}:\n${report}")
endif()
