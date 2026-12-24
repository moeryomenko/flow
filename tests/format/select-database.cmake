cmake_minimum_required(VERSION 4.4)

if(NOT DEFINED SELECTOR OR NOT DEFINED TEST_DIR)
  message(FATAL_ERROR "SELECTOR and TEST_DIR required")
endif()
file(MAKE_DIRECTORY "${TEST_DIR}")
set(db "${TEST_DIR}/input.json")
set(selection "${TEST_DIR}/selection.json")
set(output "${TEST_DIR}/context/compile_commands.json")
file(
  WRITE
  "${db}"
  [=[
[
 {"directory":"/build","file":"/src/a.cpp","output":"/build/A/a.o","command":"cc -DA a.cpp"},
 {"directory":"/build","file":"/src/a.cpp","output":"/build/B/a.o","command":"cc -DB a.cpp"},
 {"directory":"/build","file":"/src/b.cpp","output":"/build/B/b.o","arguments":["cc","b.cpp"]}
]
]=]
)

function(select expect_success)
  execute_process(
    COMMAND
    "${CMAKE_COMMAND}"
    "-DINPUT=${db}"
    "-DSELECTION=${selection}"
    "-DOUTPUT=${output}"
    -P
    "${SELECTOR}"
    RESULT_VARIABLE status
    OUTPUT_QUIET
    ERROR_QUIET
  )

  if(expect_success AND NOT status EQUAL 0)
    message(FATAL_ERROR "selection unexpectedly failed")
  elseif(NOT expect_success AND status EQUAL 0)
    message(FATAL_ERROR "selection unexpectedly succeeded")
  endif()
endfunction()
file(
  WRITE
  "${selection}"
  [=[[{"file":"/a.cpp","output":"/A/a.o"},{"file":"/b.cpp","output":"/B/b.o"}]]=]
)
select(TRUE)
file(READ "${output}" actual)
string(JSON length LENGTH "${actual}")
string(JSON command GET "${actual}" 0 command)

if(NOT length EQUAL 2 OR NOT command STREQUAL "cc -DA a.cpp")
  message(FATAL_ERROR "selected entries changed")
endif()
file(WRITE "${selection}" [=[[{"file":"/a.cpp","output":"/a.o"}]]=])
select(FALSE)
file(WRITE "${selection}" [=[[{"file":"/missing.cpp","output":"/a.o"}]]=])
select(FALSE)
file(
  WRITE
  "${selection}"
  [=[[{"file":"/a.cpp","output":"/A/a.o"},{"file":"/a.cpp","output":"/B/a.o"}]]=]
)
select(FALSE)
file(READ "${output}" after)

if(NOT after STREQUAL actual)
  message(FATAL_ERROR "failed selection changed output")
endif()
file(WRITE "${selection}" [=[[{"file":"a.cpp","output":"/A/a.o"}]]=])
select(FALSE)
execute_process(
  COMMAND
  "${CMAKE_COMMAND}"
  "-DINPUT=${db}"
  "-DSELECTION=${selection}"
  "-DOUTPUT=${db}"
  -P
  "${SELECTOR}"
  RESULT_VARIABLE status
  OUTPUT_QUIET
  ERROR_QUIET
)

if(status EQUAL 0)
  message(FATAL_ERROR "input overwrite unexpectedly succeeded")
endif()
