if(NOT IS_ABSOLUTE "${TEST_DIR}" OR NOT TEST_DIR MATCHES "/staged-fixture$")
  message(FATAL_ERROR "Expected the dedicated staged-fixture directory")
endif()
file(REMOVE_RECURSE "${TEST_DIR}")
file(
  MAKE_DIRECTORY
  "${TEST_DIR}/src"
  "${TEST_DIR}/tools"
  "${TEST_DIR}/build/format"
  "${TEST_DIR}/scratch"
  "${TEST_DIR}/bin"
)
file(
  COPY "${PROJECT_ROOT}/.clang-format" "${PROJECT_ROOT}/.clang-wsl"
  DESTINATION "${TEST_DIR}"
)
file(
  COPY "${PROJECT_ROOT}/tools/format-toolchain.json"
  DESTINATION "${TEST_DIR}/tools"
)
file(WRITE "${TEST_DIR}/CMakeLists.txt" "# fixture\n")
file(WRITE "${TEST_DIR}/src/source.cpp" "int main(){return 0;}\n")
execute_process(
  COMMAND "${GIT}" init -q "${TEST_DIR}"
  COMMAND_ERROR_IS_FATAL
  ANY
)
execute_process(
  COMMAND
  "${GIT}"
  -C
  "${TEST_DIR}"
  add
  --
  .clang-format
  .clang-wsl
  CMakeLists.txt
  src/source.cpp
  tools/format-toolchain.json
  COMMAND_ERROR_IS_FATAL
  ANY
)
file(WRITE "${TEST_DIR}/src/source.cpp" "int main() { return 0; }\n")
string(JSON entry SET "{}" directory "\"${TEST_DIR}\"")
string(JSON entry SET "${entry}" file "\"${TEST_DIR}/src/source.cpp\"")
string(
  JSON entry
  SET
  "${entry}"
  arguments
  "[\"g++\",\"-std=c++23\",\"-c\",\"${TEST_DIR}/src/source.cpp\"]"
)
file(WRITE "${TEST_DIR}/build/format/compile_commands.json" "[${entry}]")

# Two independently configured Git worktrees with CMake-generated databases.
foreach(name IN ITEMS cross-one cross-two)
  set(checkout "${TEST_DIR}/${name}")
  file(MAKE_DIRECTORY "${checkout}/src" "${checkout}/tools")
  file(
    COPY "${PROJECT_ROOT}/.clang-format" "${PROJECT_ROOT}/.clang-wsl"
    DESTINATION "${checkout}"
  )
  file(
    COPY "${PROJECT_ROOT}/tools/format-toolchain.json"
    DESTINATION "${checkout}/tools"
  )
  file(
    WRITE
    "${checkout}/CMakeLists.txt"
    "cmake_minimum_required(VERSION 4.4)\nproject(FormatFixture LANGUAGES CXX)\nadd_executable(example src/source.cpp)\ntarget_compile_features(example PRIVATE cxx_std_23)\nset_target_properties(example PROPERTIES CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)\n"
  )
  file(WRITE "${checkout}/src/source.cpp" "int  main(){return 1;}\n")
  execute_process(
    COMMAND "${GIT}" init -q "${checkout}"
    COMMAND_ERROR_IS_FATAL
    ANY
  )
  execute_process(
    COMMAND
    "${GIT}"
    -C
    "${checkout}"
    add
    --
    .clang-format
    .clang-wsl
    CMakeLists.txt
    src/source.cpp
    tools/format-toolchain.json
    COMMAND_ERROR_IS_FATAL
    ANY
  )
  execute_process(
    COMMAND
    "${CMAKE_COMMAND}"
    -S
    "${checkout}"
    -B
    "${checkout}/build/format"
    -G
    Ninja
    "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
    OUTPUT_QUIET
    COMMAND_ERROR_IS_FATAL
    ANY
  )
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${checkout}/build/format"
    OUTPUT_QUIET
    COMMAND_ERROR_IS_FATAL
    ANY
  )
endforeach()
execute_process(
  COMMAND "${TEST_EXE}" "${TEST_DIR}" "${CLI}" "${FORMATTER}"
  COMMAND_ERROR_IS_FATAL
  ANY
)
