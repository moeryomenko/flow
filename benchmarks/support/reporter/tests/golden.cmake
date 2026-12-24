foreach(fmt IN ITEMS terminal md html json)
  execute_process(
    COMMAND "${exe}" "${data}/base.tsv" "${data}/current.tsv" "${fmt}"
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE actual
  )
  file(READ "${data}/report.${fmt}" expected)
  if(NOT rc STREQUAL "0" OR NOT actual STREQUAL expected)
    message(FATAL_ERROR "Unexpected ${fmt} output or exit code ${rc}")
  endif()
  if(fmt STREQUAL "json")
    string(JSON count LENGTH "${actual}" rows)
    if(NOT count EQUAL 3)
      message(FATAL_ERROR "Invalid row count")
    endif()
  endif()
endforeach()
