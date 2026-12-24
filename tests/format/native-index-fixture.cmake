file(MAKE_DIRECTORY "${TEST_DIR}")
execute_process(
  COMMAND "${GIT}" init -q "${TEST_DIR}"
  COMMAND_ERROR_IS_FATAL
  ANY
)
set(test_name "a\nname.hpp")
file(WRITE "${TEST_DIR}/${test_name}" "staged content\n")

if(NOT IS_SYMLINK "${TEST_DIR}/unrelated-link")
  file(CREATE_LINK "${test_name}" "${TEST_DIR}/unrelated-link" SYMBOLIC)
endif()
execute_process(
  COMMAND "${GIT}" -C "${TEST_DIR}" add -- "${test_name}" unrelated-link
  COMMAND_ERROR_IS_FATAL
  ANY
)
execute_process(
  COMMAND "${GIT}" -C "${TEST_DIR}" rev-parse --verify ":${test_name}"
  OUTPUT_VARIABLE object_id
  OUTPUT_STRIP_TRAILING_WHITESPACE
  COMMAND_ERROR_IS_FATAL
  ANY
)
file(WRITE "${TEST_DIR}/blob-request" "${object_id}\n")
file(WRITE "${TEST_DIR}/${test_name}" "unstaged content\n")
execute_process(
  COMMAND "${GIT}" -C "${TEST_DIR}" ls-files --stage -z
  OUTPUT_FILE "${TEST_DIR}/index-records"
  COMMAND_ERROR_IS_FATAL
  ANY
)
execute_process(
  COMMAND
  "${GIT}"
  -C
  "${TEST_DIR}"
  diff
  --no-ext-diff
  --cached
  --name-only
  -z
  --diff-filter=ACMRT
  OUTPUT_FILE "${TEST_DIR}/changed-paths"
  COMMAND_ERROR_IS_FATAL
  ANY
)
execute_process(
  COMMAND "${GIT}" -C "${TEST_DIR}" cat-file --batch
  INPUT_FILE "${TEST_DIR}/blob-request"
  OUTPUT_FILE "${TEST_DIR}/blob-response"
  COMMAND_ERROR_IS_FATAL
  ANY
)
execute_process(
  COMMAND
  "${TEST_EXE}"
  "${TEST_DIR}/index-records"
  "${TEST_DIR}/changed-paths"
  "${TEST_DIR}/blob-response"
  COMMAND_ERROR_IS_FATAL
  ANY
)

if(DEFINED PROCESS_EXE)
  file(MAKE_DIRECTORY "${TEST_DIR}/scratch")
  execute_process(
    COMMAND
    "${PROCESS_EXE}"
    "${TEST_DIR}"
    "${TEST_DIR}/scratch"
    "${PROCESS_PROBE}"
    "${CLOSED_FD_EXE}"
    COMMAND_ERROR_IS_FATAL
    ANY
  )
endif()
