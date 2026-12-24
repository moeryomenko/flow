cmake_minimum_required(VERSION 4.4)

get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." REALPATH)
set(build "${root}/build/native-format-hook")

if(IS_SYMLINK "${root}/build" OR IS_SYMLINK "${build}")
  message(
    FATAL_ERROR "Native format bootstrap refuses a symlinked build directory"
  )
endif()
file(MAKE_DIRECTORY "${build}")

if(IS_SYMLINK "${build}/.bootstrap.lock")
  message(FATAL_ERROR "Native format bootstrap refuses a symlinked lock")
endif()
file(
  LOCK "${build}/.bootstrap.lock"
  GUARD
  PROCESS
  TIMEOUT
  600
  RESULT_VARIABLE locked
)

if(NOT locked STREQUAL "0")
  message(FATAL_ERROR "Cannot lock native format bootstrap: ${locked}")
endif()

set(
  configure_args
  -S
  "${CMAKE_CURRENT_LIST_DIR}"
  -B
  "${build}"
  -G
  Ninja
  -DCMAKE_BUILD_TYPE=Release
  -DBUILD_TESTING=OFF
  -DFLOW_FORMAT_REQUIRE_EXECUTABLE=ON
)

if(DEFINED ENV{FLOW_PROCESS_SOURCE_DIR} AND NOT "$ENV{FLOW_PROCESS_SOURCE_DIR}" STREQUAL "")
  list(
    APPEND
    configure_args
    "-DFLOW_PROCESS_SOURCE_DIR=$ENV{FLOW_PROCESS_SOURCE_DIR}"
  )
endif()

if(DEFINED ENV{FLOW_REPORTER_FETCH_JSON} AND "$ENV{FLOW_REPORTER_FETCH_JSON}" STREQUAL "ON")
  list(APPEND configure_args -DFLOW_REPORTER_FETCH_JSON=ON)
endif()
execute_process(
  COMMAND "${CMAKE_COMMAND}" ${configure_args}
  RESULT_VARIABLE configured
  OUTPUT_VARIABLE configure_output
  ERROR_VARIABLE configure_error
)

if(NOT configured STREQUAL "0")
  message(
    FATAL_ERROR
    "Native format bootstrap configure failed:\n${configure_output}${configure_error}"
  )
endif()
execute_process(
  COMMAND
  "${CMAKE_COMMAND}"
  --build
  "${build}"
  --target
  flow-native-format
  --config
  Release
  --parallel
  2
  RESULT_VARIABLE built
  OUTPUT_VARIABLE build_output
  ERROR_VARIABLE build_error
)

if(NOT built STREQUAL "0")
  message(
    FATAL_ERROR
    "Native format bootstrap build failed:\n${build_output}${build_error}"
  )
endif()
set(path_file "${build}/flow-native-format-path-Release.txt")

if(NOT EXISTS "${path_file}")
  message(FATAL_ERROR "Native format bootstrap did not produce its target path")
endif()
file(READ "${path_file}" executable)

if(NOT EXISTS "${executable}")
  message(FATAL_ERROR "Native format executable is unavailable: ${executable}")
endif()
execute_process(
  COMMAND "${executable}" hook
  WORKING_DIRECTORY "${root}"
  RESULT_VARIABLE result
)

if(NOT result MATCHES "^[0-9]+$")
  message(FATAL_ERROR "Native format hook failed to start: ${result}")
endif()
cmake_language(EXIT "${result}")
