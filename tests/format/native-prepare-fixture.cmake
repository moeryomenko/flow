file(
  MAKE_DIRECTORY
  "${TEST_DIR}/source"
  "${TEST_DIR}/other"
  "${TEST_DIR}/bad-source"
  "${TEST_DIR}/external"
  "${TEST_DIR}/clang"
  "${TEST_DIR}/scratch"
)
file(WRITE "${TEST_DIR}/source/CMakeLists.txt" "# fixture\n")
file(WRITE "${TEST_DIR}/other/CMakeLists.txt" "# fixture\n")
file(WRITE "${TEST_DIR}/bad-source/CMakeLists.txt" "# fixture\n")
file(WRITE "${TEST_DIR}/clang/ClangConfig.cmake" "# fixture\n")
execute_process(
  COMMAND "${GIT}" init -q "${TEST_DIR}/source"
  COMMAND_ERROR_IS_FATAL
  ANY
)
execute_process(
  COMMAND "${GIT}" init -q "${TEST_DIR}/other"
  COMMAND_ERROR_IS_FATAL
  ANY
)

if(NOT IS_SYMLINK "${TEST_DIR}/bad-source/build")
  file(
    CREATE_LINK "${TEST_DIR}/external" "${TEST_DIR}/bad-source/build"
    SYMBOLIC
  )
endif()
execute_process(
  COMMAND "${TEST_EXE}" "${TEST_DIR}" "${CLI}"
  COMMAND_ERROR_IS_FATAL
  ANY
)
