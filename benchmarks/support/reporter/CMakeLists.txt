cmake_minimum_required(VERSION 4.4)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(FlowReporter LANGUAGES CXX)
  include(CTest)
endif()
option(
  FLOW_REPORTER_FETCH_JSON "Allow fetching the pinned reporter JSON dependency"
  OFF
)

find_package(nlohmann_json 3.11 CONFIG QUIET)

if(NOT nlohmann_json_FOUND)

  if(NOT FLOW_REPORTER_FETCH_JSON)
    message(
      FATAL_ERROR
      "nlohmann_json >= 3.11 is required; provide it or explicitly enable FLOW_REPORTER_FETCH_JSON"
    )
  endif()
  include(FetchContent)
  set(JSON_BuildTests OFF)
  set(JSON_Install OFF)

  FetchContent_Declare(
    nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    URL_HASH
    SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
  )

  FetchContent_MakeAvailable(nlohmann_json)
endif()

add_library(flow-reporter STATIC src/report.cpp src/json.cpp)
target_link_libraries(flow-reporter PRIVATE nlohmann_json::nlohmann_json)
target_compile_features(flow-reporter PUBLIC cxx_std_23)
set_target_properties(flow-reporter PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(
  flow-reporter
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

if(BUILD_TESTING)

  add_executable(flow-report src/main.cpp)
  set_target_properties(flow-report PROPERTIES CXX_EXTENSIONS OFF)
  target_link_libraries(flow-report PRIVATE flow-reporter)
  set(FLOW_UT_INCLUDE "" CACHE PATH "Directory containing boost/ut.hpp")

  if(NOT FLOW_UT_INCLUDE)
    find_path(FLOW_UT_DISCOVERED_INCLUDE boost/ut.hpp)

    if(FLOW_UT_DISCOVERED_INCLUDE)
      set(FLOW_UT_INCLUDE "${FLOW_UT_DISCOVERED_INCLUDE}")
    endif()
  endif()
  option(
    FLOW_REPORTER_FETCH_UT "Allow fetching the pinned reporter test dependency"
    OFF
  )

  if(NOT FLOW_UT_INCLUDE AND FLOW_REPORTER_FETCH_UT)
    include(FetchContent)

    FetchContent_Declare(
      flow_ut
      GIT_REPOSITORY https://github.com/boost-ext/ut.git
      GIT_TAG f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c
      SOURCE_SUBDIR header-only-no-cmake
    )

    FetchContent_MakeAvailable(flow_ut)
    set(FLOW_UT_INCLUDE "${flow_ut_SOURCE_DIR}/include")
  endif()

  if(NOT FLOW_UT_INCLUDE)
    message(
      FATAL_ERROR
      "Boost.UT headers are required for reporter tests; provide FLOW_UT_INCLUDE or explicitly enable FLOW_REPORTER_FETCH_UT"
    )
  endif()

  add_executable(flow-report-test tests/report.cpp)
  set_target_properties(flow-report-test PROPERTIES CXX_EXTENSIONS OFF)
  target_include_directories(
    flow-report-test
    SYSTEM
    PRIVATE "${FLOW_UT_INCLUDE}"
  )
  target_link_libraries(flow-report-test PRIVATE flow-reporter)
  add_test(
    NAME flow.report.unit
    COMMAND flow-report-test "${CMAKE_CURRENT_SOURCE_DIR}/examples/run.json"
  )
  add_test(
    NAME flow.report.golden
    COMMAND
    ${CMAKE_COMMAND}
    "-Dexe=$<TARGET_FILE:flow-report>"
    "-Ddata=${CMAKE_CURRENT_SOURCE_DIR}/examples"
    -P
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/golden.cmake"
  )
endif()
