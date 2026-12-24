cmake_minimum_required(VERSION 4.4)
project(flow_native_format LANGUAGES CXX)

add_library(flow_native_format_index STATIC index.cpp prepare.cpp staged.cpp)
target_compile_features(flow_native_format_index PUBLIC cxx_std_23)
target_include_directories(
  flow_native_format_index
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_compile_options(
  flow_native_format_index
  PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic>
)
set_target_properties(
  flow_native_format_index
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)

option(
  FLOW_REPORTER_FETCH_JSON "Allow fetching the pinned reporter JSON dependency"
  OFF
)

if(NOT TARGET nlohmann_json::nlohmann_json)
  find_package(nlohmann_json 3.12.0 EXACT CONFIG QUIET)

  if(NOT nlohmann_json_FOUND)
    if(NOT FLOW_REPORTER_FETCH_JSON)
      message(
        FATAL_ERROR
        "Provide nlohmann_json 3.12.0 or enable FLOW_REPORTER_FETCH_JSON"
      )
    endif()

    include(FetchContent)
    set(JSON_BuildTests OFF)
    set(JSON_Install OFF)

    # nlohmann/json 3.12.0, MIT license; upstream release archive.
    FetchContent_Declare(
      nlohmann_json
      URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
      URL_HASH
      SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
      EXCLUDE_FROM_ALL
    )
    FetchContent_MakeAvailable(nlohmann_json)
  endif()
endif()

find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)

find_package(ZLIB REQUIRED)

find_package(Threads REQUIRED)

add_library(
  flow_native_format_runtime
  STATIC
  check.cpp
  command-line.cpp
  compile-context.cpp
  compile-database.cpp
  context-select.cpp
  format-pass.cpp
  hook-context.cpp
  publish.cpp
  runtime.cpp
  sandbox.cpp
  snapshot.cpp
)
target_compile_features(flow_native_format_runtime PUBLIC cxx_std_23)
target_include_directories(
  flow_native_format_runtime
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(
  flow_native_format_runtime
  PRIVATE
  nlohmann_json::nlohmann_json
  OpenSSL::Crypto
  ZLIB::ZLIB
  Threads::Threads
)
target_compile_options(
  flow_native_format_runtime
  PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic>
)
set_target_properties(
  flow_native_format_runtime
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)

# Temporary integration seam until the process helper is a shared target.
option(
  FLOW_FORMAT_REQUIRE_EXECUTABLE "Require the native format executable"
  OFF
)

if(NOT FLOW_PROCESS_SOURCE_DIR AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../benchmarks/support/profiling/child_process.cpp" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../benchmarks/support/profiling/child_process.hpp")
  set(
    FLOW_PROCESS_SOURCE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../../benchmarks/support/profiling"
  )
endif()

if(FLOW_FORMAT_REQUIRE_EXECUTABLE AND NOT FLOW_PROCESS_SOURCE_DIR)
  message(
    FATAL_ERROR
    "Native format bootstrap requires the reviewed child process helper"
  )
endif()

if(FLOW_PROCESS_SOURCE_DIR)
  if(NOT EXISTS "${FLOW_PROCESS_SOURCE_DIR}/child_process.cpp" OR NOT EXISTS "${FLOW_PROCESS_SOURCE_DIR}/child_process.hpp")
    message(
      FATAL_ERROR
      "FLOW_PROCESS_SOURCE_DIR must contain the reviewed process helper"
    )
  endif()

  add_library(
    flow_native_format_git
    STATIC git-process.cpp "${FLOW_PROCESS_SOURCE_DIR}/child_process.cpp"
  )
  target_include_directories(
    flow_native_format_git
    PRIVATE "${FLOW_PROCESS_SOURCE_DIR}"
  )
  target_compile_features(flow_native_format_git PRIVATE cxx_std_23)
  target_compile_options(
    flow_native_format_git
    PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic>
  )
  target_link_libraries(flow_native_format_git PRIVATE Threads::Threads)
  set_target_properties(
    flow_native_format_git
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
  )

  add_executable(flow-native-format main.cpp)
  file(
    GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/flow-native-format-path-$<CONFIG>.txt"
    CONTENT "$<TARGET_FILE:flow-native-format>"
  )
  target_link_libraries(
    flow-native-format
    PRIVATE
    flow_native_format_runtime
    flow_native_format_index
    flow_native_format_git
  )
  target_compile_options(
    flow-native-format
    PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic>
  )
  set_target_properties(
    flow-native-format
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
  )
endif()

include(CTest)

if(BUILD_TESTING)
  find_package(Git REQUIRED)

  if(NOT IS_DIRECTORY "${FLOW_UT_INCLUDE_DIR}/boost")
    message(
      FATAL_ERROR
      "Set FLOW_UT_INCLUDE_DIR to the pinned Boost.UT include directory"
    )
  endif()

  add_test(
    NAME native-format-select-database
    COMMAND
    "${CMAKE_COMMAND}"
    "-DSELECTOR=${CMAKE_CURRENT_SOURCE_DIR}/select-database.cmake"
    "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/select-fixture"
    -P
    "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/format/select-database.cmake"
  )
  set_tests_properties(
    native-format-select-database
    PROPERTIES
    LABELS "unit"
    TIMEOUT
    30
  )

  add_executable(
    flow_native_format_runtime_test
    "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/format/native-runtime.cpp"
  )
  target_include_directories(
    flow_native_format_runtime_test
    SYSTEM
    PRIVATE "${FLOW_UT_INCLUDE_DIR}"
  )
  target_link_libraries(
    flow_native_format_runtime_test
    PRIVATE flow_native_format_runtime flow_native_format_index
  )
  target_compile_options(
    flow_native_format_runtime_test
    PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic>
  )
  set_target_properties(
    flow_native_format_runtime_test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
  )
  add_test(
    NAME native-format-runtime
    COMMAND
    flow_native_format_runtime_test
    "${CMAKE_CURRENT_SOURCE_DIR}/../format-toolchain.json"
    "${CMAKE_CURRENT_BINARY_DIR}"
  )
  set_tests_properties(
    native-format-runtime
    PROPERTIES
    LABELS "unit"
    TIMEOUT
    30
  )

  add_executable(
    flow_native_format_index_test
    "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/format/native-index.cpp"
  )
  target_include_directories(
    flow_native_format_index_test
    SYSTEM
    PRIVATE "${FLOW_UT_INCLUDE_DIR}"
  )
  target_link_libraries(
    flow_native_format_index_test
    PRIVATE flow_native_format_index
  )
  target_compile_options(
    flow_native_format_index_test
    PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic>
  )
  set_target_properties(
    flow_native_format_index_test
    PROPERTIES
    CXX_EXTENSIONS
    OFF
    CXX_SCAN_FOR_MODULES
    OFF
  )
  add_test(NAME native-format-index COMMAND flow_native_format_index_test)
  set_tests_properties(native-format-index PROPERTIES LABELS "unit" TIMEOUT 30)

  add_test(
    NAME native-format-real-index
    COMMAND
    "${CMAKE_COMMAND}"
    "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/git-fixture"
    "-DTEST_EXE=$<TARGET_FILE:flow_native_format_index_test>"
    "-DGIT=${GIT_EXECUTABLE}"
    -P
    "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/format/native-index-fixture.cmake"
  )
  set_tests_properties(
    native-format-real-index
    PROPERTIES
    LABELS "integration"
    TIMEOUT
    30
  )

  if(TARGET flow_native_format_git)
    if(FLOW_FORMATTER_TEST_EXECUTABLE)
      add_executable(
        flow_native_format_staged_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/format/native-staged.cpp"
      )
      add_dependencies(flow_native_format_staged_test flow-native-format)
      target_include_directories(
        flow_native_format_staged_test
        SYSTEM
        PRIVATE "${FLOW_UT_INCLUDE_DIR}"
      )
      target_include_directories(
        flow_native_format_staged_test
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
      )
      target_link_libraries(
        flow_native_format_staged_test
        PRIVATE flow_native_format_git
      )
      target_compile_features(flow_native_format_staged_test PRIVATE cxx_std_23)
      set_target_properties(
        flow_native_format_staged_test
        PROPERTIES
        CXX_EXTENSIONS
        OFF
        CXX_SCAN_FOR_MODULES
        OFF
      )
      add_test(
        NAME native-format-staged-real
        COMMAND
        "${CMAKE_COMMAND}"
        "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/staged-fixture"
        "-DPROJECT_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/../.."
        "-DTEST_EXE=$<TARGET_FILE:flow_native_format_staged_test>"
        "-DCLI=$<TARGET_FILE:flow-native-format>"
        "-DFORMATTER=${FLOW_FORMATTER_TEST_EXECUTABLE}"
        "-DGIT=${GIT_EXECUTABLE}"
        "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
        -P
        "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/format/native-staged-fixture.cmake"
      )
      set_tests_properties(
        native-format-staged-real
        PROPERTIES
        LABELS "integration"
        TIMEOUT
        180
      )
    endif()

    add_executable(
      flow_native_format_prepare_test
      "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/format/native-prepare.cpp"
    )
    target_include_directories(
      flow_native_format_prepare_test
      SYSTEM
      PRIVATE "${FLOW_UT_INCLUDE_DIR}"
    )
    target_link_libraries(
      flow_native_format_prepare_test
      PRIVATE flow_native_format_index flow_native_format_git
    )
    add_dependencies(flow_native_format_prepare_test flow-native-format)
    target_compile_options(
      flow_native_format_prepare_test
      PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic>
    )
    set_target_properties(
      flow_native_format_prepare_test
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
    )
    add_test(
      NAME native-format-prepare
      COMMAND
      "${CMAKE_COMMAND}"
      "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/prepare-fixture"
      "-DTEST_EXE=$<TARGET_FILE:flow_native_format_prepare_test>"
      "-DCLI=$<TARGET_FILE:flow-native-format>"
      "-DGIT=${GIT_EXECUTABLE}"
      -P
      "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/format/native-prepare-fixture.cmake"
    )
    set_tests_properties(
      native-format-prepare
      PROPERTIES
      LABELS "unit;integration"
      TIMEOUT
      30
    )

    add_executable(
      flow_native_format_process_test
      "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/format/native-process.cpp"
    )
    target_include_directories(
      flow_native_format_process_test
      SYSTEM
      PRIVATE "${FLOW_UT_INCLUDE_DIR}"
    )
    target_include_directories(
      flow_native_format_process_test
      PRIVATE "${FLOW_PROCESS_SOURCE_DIR}"
    )
    target_link_libraries(
      flow_native_format_process_test
      PRIVATE
      flow_native_format_index
      flow_native_format_git
      flow_native_format_runtime
    )
    target_compile_options(
      flow_native_format_process_test
      PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic>
    )
    set_target_properties(
      flow_native_format_process_test
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
    )

    add_executable(
      flow_native_format_process_probe
      "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/format/native-process-probe.cpp"
    )
    target_compile_features(flow_native_format_process_probe PRIVATE cxx_std_23)
    target_link_libraries(
      flow_native_format_process_probe
      PRIVATE Threads::Threads
    )
    set_target_properties(
      flow_native_format_process_probe
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
    )

    add_executable(
      flow_native_format_closed_fd_test
      "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/format/native-closed-fd.cpp"
    )
    target_include_directories(
      flow_native_format_closed_fd_test
      PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    target_link_libraries(
      flow_native_format_closed_fd_test
      PRIVATE flow_native_format_git
    )
    target_compile_features(
      flow_native_format_closed_fd_test
      PRIVATE cxx_std_23
    )
    set_target_properties(
      flow_native_format_closed_fd_test
      PROPERTIES
      CXX_EXTENSIONS
      OFF
      CXX_SCAN_FOR_MODULES
      OFF
    )
    add_test(
      NAME native-format-process
      COMMAND
      "${CMAKE_COMMAND}"
      "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/process-fixture"
      "-DTEST_EXE=$<TARGET_FILE:flow_native_format_index_test>"
      "-DPROCESS_EXE=$<TARGET_FILE:flow_native_format_process_test>"
      "-DPROCESS_PROBE=$<TARGET_FILE:flow_native_format_process_probe>"
      "-DCLOSED_FD_EXE=$<TARGET_FILE:flow_native_format_closed_fd_test>"
      "-DGIT=${GIT_EXECUTABLE}"
      -P
      "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/format/native-index-fixture.cmake"
    )
    set_tests_properties(
      native-format-process
      PROPERTIES
      LABELS "integration"
      TIMEOUT
      30
    )
  endif()
endif()
